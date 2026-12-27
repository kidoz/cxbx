# SPDX-License-Identifier: MIT
"""Relate NT waits to resource lifetimes without ordering different producers."""

from collections import Counter, defaultdict
from itertools import zip_longest
from typing import Any

import tracegrammar

type Row = dict[str, Any]
MAX_CALLS = 8192
MAX_OPERANDS = 32768
WAITS = {"wait_single", "wait_single_ex", "wait_multiple", "signal_wait", "signal_wait_ex"}
SIGNALS = {"set_event", "pulse_event", "release_semaphore", "release_mutant", "internal_set"}
CREATES = {"create_event", "create_semaphore", "create_mutant"}
KERNEL = "src/cxbx/src/hle/kernel/"


def label(group: str, index: int) -> str:
    return str(tracegrammar.VALUE_SETS[group]["values"].get(index, "unknown"))


def location(op: str) -> str:
    if op in WAITS:
        return KERNEL + "object_wait.cpp"
    if op in {"duplicate", "open_object", "internal_set", "close"}:
        return KERNEL + "object_handles.cpp"
    return KERNEL + "kernel_emulation.cpp"


class History:
    def __init__(self) -> None:
        self.started = self.ended = False
        self.pending: dict[tuple[int, int], Row] = {}
        self.calls: list[Row] = []
        self.operands = 0
        self.limits: set[str] = set()
        self.delivery: Counter[str] = Counter()
        self.failed_delivery: list[Row] = []
        self.callbacks: dict[tuple[int, int, int], Row] = {}
        self.changes: dict[int, list[Row]] = {}
        self.by_resource: dict[int, list[Row]] = defaultdict(list)

    def observe(self, record: Row, key: str) -> None:
        slot, seq = record["thread_index"], record["lseq"]
        a, b, c, d = record["values"]
        if key == "audio_delivery":
            path = label("delivery_path", c)
            self.delivery[path] += 1
            identity = (slot, a, b)
            row = dict(thread=slot, lseq=str(seq), stream=a, packet=b, resource=d, path=path)
            if path == "callback_begin":
                if len(self.callbacks) < MAX_CALLS:
                    self.callbacks[identity] = row
                else:
                    self.limits.add("callback tracking full")
            elif path == "callback_return":
                if not self.callbacks.pop(identity, None):
                    self.delivery["unpaired_return"] += 1
            elif path == "event_failed" and len(self.failed_delivery) < 8:
                self.failed_delivery.append(row)
            return
        if key == "ke_change":
            op = label("sync_op", a)
            if len(self.changes) >= MAX_CALLS and c not in self.changes:
                self.limits.add("Ke object tracking full")
                return
            if op in CREATES:
                self.changes[c] = []
            recent = self.changes.setdefault(c, [])
            recent.append(dict(thread=slot, lseq=str(seq), op=op, caller=b, value=d))
            del recent[:-4]
            return
        if key == "nt_begin":
            if len(self.calls) >= MAX_CALLS:
                self.limits.add("operation tracking full")
                return
            call_id = (slot, seq & 0xFFFFFFFF)
            if call_id in self.pending:
                self.limits.add("ambiguous call ID")
                return
            op = label("sync_op", a)
            if op == "unknown":
                self.limits.add("unknown operation")
            call: Row = dict(
                thread=slot,
                lseq=str(seq),
                op=op,
                caller=f"0x{b:08X}",
                parameter=c,
                detail=d,
                operands=[],
                source=location(op),
            )
            if op in WAITS:
                call.update(
                    kind=("any" if d & 1 else "all") if op == "wait_multiple" else "single",
                    alertable=bool(d & 2),
                    timeout="supplied" if d & 4 else "infinite",
                    mode=d >> 8,
                )
            call["tick"] = str(record["tick"])
            self.calls.append(call)
            self.pending[call_id] = call
            return
        item = self.pending.get((slot, a))
        if not item:
            self.limits.add("missing entry")
            return
        if key == "nt_operand":
            if self.operands >= MAX_OPERANDS or b >= 64 or b != len(item["operands"]):
                self.limits.add("incomplete or excessive operands")
                return
            self.operands += 1
            role = (
                "signal"
                if item["op"].startswith("signal_wait") and b == 0
                else ("wait" if item["op"] in WAITS else "handle")
            )
            item["operands"].append(dict(index=b, handle=f"0x{c:08X}", resource=d, role=role))
            if d:
                self.by_resource[d].append(item)
            return
        self.pending.pop((slot, a))
        stage = label("sync_stage", b)
        if record["tick"] >= int(item["tick"]):
            record["duration_ticks"] = record["tick"] - int(item["tick"])
        item.update(stage=stage, status=f"0x{c:08X}", end=str(seq), end_tick=str(record["tick"]))
        if (
            stage == "unknown"
            or d != len(item["operands"])
            or (item["op"] in WAITS and stage == "native" and d != item["parameter"])
        ):
            self.limits.add("incomplete operation")
        if item.get("kind") == "any" and c < d and stage == "native":
            item["winner"] = c

    def links(self, call: Row) -> list[Row]:
        result = []
        for operand in call["operands"][:8]:
            if operand["role"] != "wait":
                continue
            resource = operand["resource"]
            candidates = []
            for other in reversed(self.by_resource.get(resource, [])):
                if other is call or int(other["tick"]) > int(
                    call.get("end_tick", "18446744073709551615")
                ):
                    continue
                op = other["op"]
                if op in SIGNALS or (
                    op.startswith("signal_wait") and other["operands"][0]["resource"] == resource
                ):
                    candidates.append(
                        {
                            k: other[k]
                            for k in ("op", "thread", "lseq", "caller", "stage", "status")
                            if k in other
                        }
                    )
                    if len(candidates) == 4:
                        break
            result.append(dict(**operand, signal_attempts=candidates))
        return result

    def summary(self, valid: bool, waits: list[Row]) -> Row:
        limits = sorted(self.limits)
        if not valid:
            limits.append("partial or damaged capture")
        if not self.started:
            limits.append("no coverage marker")
        elif not self.ended:
            limits.append("missing final drain")
        if self.pending:
            limits.append("unfinished calls")
        active = [v for v in self.pending.values() if v["op"] in WAITS][:8]
        failures = [v for v in self.calls if int(v.get("status", "0"), 16) & 0x80000000]
        for wait in waits:
            for obj in wait.get("objects", []):
                if changes := self.changes.get(obj["address"]):
                    obj["address_observations"] = changes
        return dict(
            coverage="limited" if limits else "full",
            limitations=limits,
            operations=len(self.calls),
            failures=len(failures),
            first_failures=[c.copy() for c in failures[:4]],
            recent_waits=[
                dict(**v, history=self.links(v))
                for v in [c for c in self.calls if c["op"] in WAITS and "end" in c][-4:]
            ],
            open_waits=[dict(**v, history=self.links(v)) for v in active],
            delivery=dict(self.delivery),
            failed_delivery=self.failed_delivery,
            open_callbacks=list(self.callbacks.values())[:8],
        )

    def producers(self) -> dict[int, list[Row]]:
        # Map each captured resource to its creation site and occurrence. Two
        # producers creating objects at one site cannot be aligned by drain order.
        sites: dict[tuple[str, str], set[int]] = defaultdict(set)
        occurrence: Counter[tuple[str, str]] = Counter()
        origins: dict[int, tuple[str, str, int]] = {}
        ambiguous: set[int] = set()
        for call in self.calls:
            if call["op"] in CREATES and call.get("status") == "0x00000000" and call["operands"]:
                site = (call["op"], call["caller"])
                sites[site].add(call["thread"])
                occurrence[site] += 1
                identity = call["operands"][0]["resource"]
                if not identity or identity in origins:
                    ambiguous.add(identity)
                else:
                    origins[identity] = (*site, occurrence[site])
        result: dict[int, list[Row]] = defaultdict(list)
        for call in self.calls:
            if call["op"] in {"close", "duplicate"} and not any(
                o["resource"] for o in call["operands"]
            ):
                continue  # Non-sync host handles have no identity in this stream.
            names: list[tuple[str, str, int] | str | None] = []
            for operand in call["operands"]:
                origin = origins.get(operand["resource"])
                if origin and operand["resource"] not in ambiguous and len(sites[origin[:2]]) == 1:
                    names.append(origin)
                elif call.get("stage") == "lookup" and not operand["resource"]:
                    names.append("unresolved")
                else:
                    names.append(None)
            call["bindings"] = names
            result[call["thread"]].append(call)
        return result


def compare_thread(old: list[Row], new: list[Row]) -> Row:
    fields = ("op", "caller", "parameter", "detail", "bindings", "stage", "status")
    for pos, (a, b) in enumerate(zip_longest(old, new)):
        if any(c and None in c["bindings"] for c in (a, b)):
            return dict(verdict="inconclusive", reason="unresolved resource lifetime")
        if a and b and all(a.get(k) == b.get(k) for k in fields):
            continue

        def site(r: Row | None) -> tuple[str, str] | None:
            return (r["op"], r["caller"]) if r else None

        reason = "changed operation"
        check = "Compare the guest caller and the operands before the native call."
        focus = b or a
        assert focus
        if site(a) != site(b):
            if a and (not b or (pos + 1 < len(old) and site(old[pos + 1]) == site(b))):
                reason = "operation missing in candidate"
                focus = a
                check = "Check the preceding guest branch or callback at the baseline caller."
            elif b and (not a or (pos + 1 < len(new) and site(new[pos + 1]) == site(a))):
                reason = "additional operation in candidate"
        elif a and b:
            if b["stage"] == "lookup" and a["stage"] != b["stage"]:
                reason = "handle lookup failed"
                check = "Check handle publication, transfer and close before pinning."
            elif a["bindings"] != b["bindings"]:
                reason = "different target object"
                check = "Inspect the guest argument in EmuPinSyncHandle or WithWaitHandles."
            elif a["status"] != b["status"]:
                reason = "different return status"
                check = "Inspect the native result, resets and competing waiters on these objects."
        # A successful intervening poll can hide an earlier bad signal.
        # Look for the next aligned wait that actually changed its outcome.
        changed_wait = None
        i = pos + int(reason == "operation missing in candidate")
        j = pos + int(reason == "additional operation in candidate")
        for prior, current in zip(old[i : i + 32], new[j : j + 32], strict=False):
            if site(prior) != site(current):
                break
            if prior["op"] in WAITS and prior["status"] != current["status"]:
                changed_wait = dict(
                    op=prior["op"],
                    caller=prior["caller"],
                    baseline=prior["status"],
                    candidate=current["status"],
                    thread=current["thread"],
                    lseq=current["lseq"],
                )
                break
        return dict(
            verdict="different",
            changed_wait=changed_wait,
            position=pos + 1,
            reason=reason,
            op=focus["op"],
            caller=focus["caller"],
            source=focus["source"],
            next_check=check,
            baseline=a,
            candidate=b,
        )
    return dict(verdict="match", operations=len(old))


def compare(before: History, after: History, old_slot: int | None, slot: int | None) -> Row:
    left, right = before.producers(), after.producers()
    if slot is not None:
        if not (old_slot in left and slot in right):
            return dict(verdict="inconclusive", reason="no NT calls on selected producer")
        return compare_thread(left[old_slot], right[slot])

    # Infer a producer role only for a unique first guest call site.
    def roles(producers: dict[int, list[Row]]) -> dict[tuple[str, str], list[int]]:
        groups: dict[tuple[str, str], list[int]] = defaultdict(list)
        for index, calls in producers.items():
            groups[(calls[0]["op"], calls[0]["caller"])].append(index)
        return groups

    a, b = roles(left), roles(right)
    if not a or a.keys() != b.keys() or any(len(ids) != 1 for ids in [*a.values(), *b.values()]):
        return dict(verdict="inconclusive", reason="ambiguous producers, select both thread slots")
    results = [compare_thread(left[a[key][0]], right[b[key][0]]) for key in sorted(a)]
    differences = [r for r in results if r["verdict"] == "different"]
    if len(differences) == 1:
        return differences[0]
    if differences:
        return dict(verdict="different", producer_changes=differences[:8])
    return next(
        (r for r in results if r["verdict"] != "match"),
        dict(verdict="match", operations=sum(len(rows) for rows in left.values())),
    )
