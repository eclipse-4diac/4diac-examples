#!/usr/bin/env python3
#*******************************************************************************
# Copyright (c) 2026 MSR Software GmbH
#
# This program and the accompanying materials are made available under the
# terms of the Eclipse Public License 2.0 which is available at
# http://www.eclipse.org/legal/epl-2.0.
#
# SPDX-License-Identifier: EPL-2.0 AND CC0-1.0
#
# AI Disclosure: This file was largely generated with Anthropic Claude.
# The AI-generated portions are made available under CC0-1.0.
#
# Contributors:
#   Moritz Pflaum - initial implementation
#*******************************************************************************
"""Deploys the application of a 4diac system file to one FORTE device, without the IDE.

Meant for headless runs and checks; the IDE deployment does the same for this project. Every resource of the device
is deployed. Subapps are flattened like the IDE does it: every FB of an element mapped to a resource becomes
<App>.<SubApp>...<FB> in that resource (untyped subapps from the system file, typed subapps from their .sub file in the
project Type Library), connections through subapp interfaces become connections between the FBs behind them, and
parameters of subapp inputs are written to the FB inputs they feed. Groups are only visual. Then the resource network
connections (START.COLD/WARM) are added. Connections between resources are reported as errors; data between resources
goes over communication FBs (e.g. PUBLISH/SUBSCRIBE on loc[...]). FB types from the project Type Library with a
ForteTypeOverride attribute (generated EtherCAT devices) are created as that FORTE type.

Order: deploying first deletes every resource on the device, in the order of the system file, then any other resource
FORTE reports; the new resources start in reverse order, so the resources at the end of the system file (e.g.
Logging, the subscribers) run before the first one (IoRt) starts. --undeploy deletes in the order of the system file:
the measurement in IoRt ends before Logging closes its files.

The management protocol client (one TCP connection for all requests) and the wait for the ecsim status file are part
of this file.
"""
from __future__ import annotations

import argparse
import json
import re
import socket
import struct
import sys
import time
import xml.etree.ElementTree as ET
from dataclasses import dataclass, field
from pathlib import Path
from xml.sax.saxutils import escape

CONNECTION_KINDS = ("EventConnections", "DataConnections", "AdapterConnections")


def _frame(text: str) -> bytes:
    data = text.encode()
    return b"\x50" + struct.pack(">H", len(data)) + data


class Forte:
    def __init__(self, host: str, port: int, timeout: float = 30.0) -> None:
        self.sock = socket.create_connection((host, port), timeout=timeout)
        self.request_id = 0

    def close(self) -> None:
        self.sock.close()

    def _recv(self, n: int) -> bytes:
        buf = b""
        while len(buf) < n:
            chunk = self.sock.recv(n - len(buf))
            if not chunk:
                raise ConnectionError("FORTE closed the management connection")
            buf += chunk
        return buf

    def request(self, dest: str, body: str) -> tuple[bool, str]:
        self.request_id += 1
        body = body.replace('ID="#"', f'ID="{self.request_id}"')
        self.sock.sendall(_frame(dest) + _frame(body))
        (length,) = struct.unpack(">H", self._recv(3)[1:])
        response = self._recv(length).decode()
        return "Reason=" not in response, response

    def create_resource(self, res: str) -> tuple[bool, str]:
        return self.request("", f'<Request ID="#" Action="CREATE"><FB Name="{res}" Type="iec61499::system::EMB_RES"/></Request>')

    def create_fb(self, name: str, fb_type: str, res: str) -> tuple[bool, str]:
        return self.request(res, f'<Request ID="#" Action="CREATE"><FB Name="{name}" Type="{fb_type}"/></Request>')

    def connect(self, source: str, destination: str, res: str) -> tuple[bool, str]:
        return self.request(res, f'<Request ID="#" Action="CREATE"><Connection Source="{source}" Destination="{destination}"/></Request>')

    def write(self, destination: str, value: str, res: str) -> tuple[bool, str]:
        return self.request(res, f'<Request ID="#" Action="WRITE"><Connection Source="{value}" Destination="{destination}"/></Request>')

    def start(self, res: str) -> tuple[bool, str]:
        return self.request(res, '<Request ID="#" Action="START"/>')

    def resources(self) -> list[str]:
        _, response = self.request("", '<Request ID="#" Action="QUERY"><FB Name="*" Type="*"/></Request>')
        return re.findall(r'<FB Name="([^"]+)"', response)

    def undeploy(self, res: str) -> None:
        # KILL on a resource that does not exist stops the whole FORTE process, so check first.
        if res not in self.resources():
            return
        self.request("", f'<Request ID="#" Action="KILL"><FB Name="{res}" Type=""/></Request>')
        self.request("", f'<Request ID="#" Action="DELETE"><FB Name="{res}" Type=""/></Request>')


def ecsim_status(homedir: Path, master: int = 0) -> dict:
    try:
        return json.loads((homedir / str(master) / "ecsim.status").read_text())
    except (OSError, ValueError):
        return {}


def wait_for_ecsim(homedir: Path, since_ns: int, timeout: float) -> dict:
    """Waits until ecsim has processed a controller activation newer than since_ns (CLOCK_REALTIME)."""
    end = time.time() + timeout
    while time.time() < end:
        status = ecsim_status(homedir)
        if status.get("state") in ("running", "error") and status.get("controller_activated_ns", 0) > since_ns:
            return status
        time.sleep(0.2)
    return ecsim_status(homedir)


def qualified_type_name(root: ET.Element) -> str:
    package = root.find("CompilerInfo")
    if package is not None and package.get("packageName"):
        return f"{package.get('packageName')}::{root.get('Name')}"
    return root.get("Name")


def type_overrides(type_library: Path) -> dict[str, str]:
    overrides = {}
    for fbt in type_library.rglob("*.fbt"):
        root = ET.parse(fbt).getroot()
        for attr in root.findall("Attribute"):
            if attr.get("Name") == "eclipse4diac::core::ForteTypeOverride":
                overrides[qualified_type_name(root)] = attr.get("Value").strip("'")
    return overrides


def subapp_types(type_library: Path) -> dict[str, ET.Element]:
    return {qualified_type_name(root): root for root in (ET.parse(sub).getroot() for sub in type_library.rglob("*.sub"))}


@dataclass
class FlatNetwork:
    """FBs and pin-to-pin edges of a flattened application; subapp interface pins are pass-through nodes."""
    fbs: list[tuple[str, str]] = field(default_factory=list)  # qualified name, type
    params: dict[str, str] = field(default_factory=dict)  # qualified FB or subapp pin -> value
    edges: dict[str, list[str]] = field(default_factory=dict)  # source pin -> destination pins
    subapps: set[str] = field(default_factory=set)


def interface_defaults(interface: ET.Element | None) -> dict[str, str]:
    if interface is None:
        return {}
    return {var.get("Name"): var.get("InitialValue") for var in interface.iter("VarDeclaration")
            if var.get("InitialValue") is not None}


def flatten(network: ET.Element, prefix: str, types: dict[str, ET.Element], flat: FlatNetwork) -> None:
    def pin(name: str) -> str:
        return prefix + name

    for fb in network.findall("FB"):
        flat.fbs.append((pin(fb.get("Name")), fb.get("Type")))
        for param in fb.findall("Parameter"):
            flat.params[pin(f"{fb.get('Name')}.{param.get('Name')}")] = param.get("Value")
    for subapp in network.findall("SubApp"):
        name = pin(subapp.get("Name"))
        flat.subapps.add(name)
        if subapp.get("Type"):
            subapp_type = types.get(subapp.get("Type"))
            if subapp_type is None:
                raise ValueError(f"subapp type {subapp.get('Type')} of {name} not in the Type Library")
            inner, interface = subapp_type.find("SubAppNetwork"), subapp_type.find("SubAppInterfaceList")
        else:
            inner, interface = subapp.find("SubAppNetwork"), subapp.find("SubAppInterfaceList")
        values = interface_defaults(interface)
        values.update({p.get("Name"): p.get("Value") for p in subapp.findall("Parameter")})
        for var, value in values.items():
            flat.params[f"{name}.{var}"] = value
        if inner is not None:
            flatten(inner, f"{name}.", types, flat)
    for kind in CONNECTION_KINDS:
        for conn in network.findall(f"{kind}/Connection"):
            flat.edges.setdefault(pin(conn.get("Source")), []).append(pin(conn.get("Destination")))


def owner(pin: str) -> str:
    return pin.rsplit(".", 1)[0]


def fb_destinations(flat: FlatNetwork, source: str) -> list[str]:
    """FB input pins reached from source, following connections through subapp interface pins."""
    result, stack, seen = [], list(flat.edges.get(source, [])), set()
    while stack:
        destination = stack.pop()
        if destination in seen:
            continue
        seen.add(destination)
        if owner(destination) in flat.subapps:
            stack.extend(flat.edges.get(destination, []))
        else:
            result.append(destination)
    return result


@dataclass
class ResourcePlan:
    """FBs, parameters and connections of one resource, in deploy order."""
    resource: str
    fbs: list[tuple[str, str]] = field(default_factory=list)
    params: dict[str, str] = field(default_factory=dict)
    connections: list[tuple[str, str]] = field(default_factory=list)
    errors: list[str] = field(default_factory=list)


def plan_resource(app_flat: FlatNetwork, resource: ET.Element, device: str, root: ET.Element,
                  overrides: dict[str, str], app_elements: set[str]) -> ResourcePlan:
    plan = ResourcePlan(resource.get("Name"))
    target = f"{device}.{plan.resource}"
    mapped = {m.get("From") for m in root.findall("Mapping") if m.get("To") == target}
    flat = FlatNetwork(app_flat.fbs, app_flat.params, {k: list(v) for k, v in app_flat.edges.items()}, app_flat.subapps)
    for conn in resource.findall("FBNetwork/*/Connection"):
        flat.edges.setdefault(conn.get("Source"), []).append(conn.get("Destination"))

    def is_mapped(name: str) -> bool:
        return any(name == m or name.startswith(m + ".") for m in mapped)

    def is_app(name: str) -> bool:
        return any(name == n or name.startswith(n + ".") for n in app_elements)

    plan.fbs = [(name, overrides.get(fb_type, fb_type)) for name, fb_type in flat.fbs if is_mapped(name)]
    deployed = {name for name, _ in plan.fbs}

    for source in list(flat.params):
        if owner(source) in deployed:
            plan.params.setdefault(source, flat.params[source])
    for source, value in flat.params.items():
        if owner(source) in flat.subapps and is_mapped(owner(source)):
            for destination in fb_destinations(flat, source):
                if owner(destination) in deployed:
                    plan.params.setdefault(destination, value)
    for source in flat.edges:
        # FBs of the application only if mapped here; anything else is a resource FB (e.g. START)
        if owner(source) in flat.subapps or (is_app(owner(source)) and owner(source) not in deployed):
            continue
        for destination in fb_destinations(flat, source):
            if owner(destination) in deployed or not is_app(owner(destination)):
                plan.connections.append((source, destination))
            elif owner(source) in deployed:
                plan.errors.append(f"connection {source} -> {destination} leaves the resource {plan.resource}")
    return plan


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    parser.add_argument("system", type=Path)
    parser.add_argument("--device", default="ForteSim")
    parser.add_argument("--source-device", metavar="DEVICE",
                        help="deploy the mapping of this device to --device (default: --device, or the one device "
                             "with mappings if nothing is mapped to --device)")
    parser.add_argument("--host", default="localhost")
    parser.add_argument("--port", type=int, help="default: port of the device's MGR_ID")
    parser.add_argument("--undeploy", action="store_true",
                        help="only delete the resources (ends the measurement, CSV_WRITER closes its files)")
    parser.add_argument("--wait-ecsim", type=Path, metavar="HOMEDIR",
                        help="after the deploy wait until ecsim (FAKE_EC_HOMEDIR) has seen the bus activation")
    parser.add_argument("--dry-run", action="store_true", help="only print the flattened FBs, parameters and connections")
    args = parser.parse_args()

    root = ET.parse(args.system).getroot()
    devices = {d.get("Name"): d for d in root.findall("Device")}
    device = devices[args.device]
    port = args.port
    if port is None:
        mgr = next(p.get("Value") for p in device.findall("Parameter") if p.get("Name") == "MGR_ID")
        port = int(re.search(r":(\d+)", mgr).group(1))
    # The IDE keeps a mapping (and the resource connections to mapped FBs) only on one device. If nothing is mapped
    # to the target, deploy what is mapped to the one device that has mappings, e.g. a ForteHw mapping to ForteSim.
    mapped_to = {m.get("To").split(".")[0] for m in root.findall("Mapping")}
    source_device = args.source_device or args.device
    if args.source_device is None and args.device not in mapped_to and not args.undeploy:
        if len(mapped_to) != 1:
            print(f"deploy_sys: nothing mapped to {args.device}; choose the mapping with --source-device "
                  f"({', '.join(sorted(mapped_to))})", file=sys.stderr)
            return 1
        source_device = mapped_to.pop()
    if source_device != args.device:
        print(f"deploy_sys: deploying the mapping of {source_device} to {args.device}")
    if source_device not in devices:
        print(f"deploy_sys: no device {source_device} in {args.system.name}", file=sys.stderr)
        return 1
    type_library = args.system.parent / "Type Library"
    overrides = type_overrides(type_library)

    app_flat = FlatNetwork()
    for app in root.findall("Application"):
        flatten(app.find("SubAppNetwork"), f"{app.get('Name')}.", subapp_types(type_library), app_flat)
    app_elements = app_flat.subapps | {name for name, _ in app_flat.fbs}
    resources = [r.get("Name") for r in devices[source_device].findall("Resource")]
    plans = [plan_resource(app_flat, resource, source_device, root, overrides, app_elements)
             for resource in devices[source_device].findall("Resource")]
    errors = [e for plan in plans for e in plan.errors]

    if args.dry_run:
        for plan in plans:
            for name, fb_type in plan.fbs:
                print(f"FB {plan.resource} {name} {fb_type}")
            for name, value in plan.params.items():
                print(f"PARAM {plan.resource} {name} := {value}")
            for source, destination in plan.connections:
                print(f"CONN {plan.resource} {source} -> {destination}")
        for e in errors:
            print(f"  ERROR {e}", file=sys.stderr)
        return 1 if errors else 0

    try:
        forte = Forte(args.host, port)
    except OSError as e:
        print(f"deploy_sys: no FORTE on {args.host}:{port} ({e})", file=sys.stderr)
        return 1
    for resource in resources + [r for r in forte.resources() if r not in resources]:
        forte.undeploy(resource)
    if args.undeploy:
        forte.close()
        print(f"deploy_sys: {args.device} ({args.host}:{port}) undeployed")
        return 0
    deployed_ns = time.time_ns()

    def step(what: str, result: tuple[bool, str]) -> None:
        if not result[0]:
            errors.append(f"{what}: {result[1][:200]}")

    for plan in plans:
        step(plan.resource, forte.create_resource(plan.resource))
        for name, fb_type in plan.fbs:
            step(name, forte.create_fb(name, fb_type, plan.resource))
        for name, value in plan.params.items():
            step(name, forte.write(name, escape(value, {'"': "&quot;"}), plan.resource))
        for source, destination in plan.connections:
            step(f"{source}->{destination}", forte.connect(source, destination, plan.resource))
    for plan in reversed(plans):
        step(f"start {plan.resource}", forte.start(plan.resource))
    forte.close()

    print(f"deploy_sys: {args.system.name} to {args.device} ({args.host}:{port}): "
          + ", ".join(f"{plan.resource} {len(plan.fbs)} FBs" for plan in plans))
    if args.wait_ecsim and not errors:
        status = wait_for_ecsim(args.wait_ecsim, deployed_ns, 20.0)
        print(f"deploy_sys: ecsim generation {status.get('generation')}, "
              f"needs reactivation: {status.get('controller_needs_reactivation')}")
    for e in errors:
        print(f"  ERROR {e}", file=sys.stderr)
    return 1 if errors else 0


if __name__ == "__main__":
    sys.exit(main())
