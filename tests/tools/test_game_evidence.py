# SPDX-License-Identifier: MIT
"""Exercise offline triage and save/reload isolation with synthetic run evidence."""

import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import run_title
import save_reload
import triage_batch


class GameEvidenceTests(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)
        self.plan = self.root / "plan.toml"
        self.plan.write_text(
            "".join(
                f'[[scenario]]\nname="{phase}"\nxbe="game.xbe"\n'
                f'expect="clean exit"\ncheckpoints=["{phase} done"]\n'
                for phase in ("save", "reload")
            )
        )
        self.exe = self.root / "emulator.exe"
        self.exe.touch()
        (self.root / "game.xbe").touch()
        self.stores: list[Path] = []
        self.reload_file = "slot.dat"
        self.fail_save = False
        self.enterContext(patch.object(run_title, "main", side_effect=self.launch))
        self.enterContext(patch("builtins.print"))

    def launch(self, argv: list[str]) -> int:
        self.assertNotIn("--isolated-data", argv)
        self.assertIn("CXBX_FILEIO_TRACE=2", argv)
        store = Path(argv[argv.index("--data-root") + 1])
        self.stores.append(store)
        phase = argv[argv.index("--scenario") + 1]
        folder = Path(argv[argv.index("--out") + 1]) / "run"
        folder.mkdir()
        name = "SLOT.dat" if phase == "save" else self.reload_file
        operation = "write" if phase == "save" else "read"
        (folder / "run.log").write_text(
            f'FIO| open path="U:\\{name}" handle=1 status=0\n'
            f"FIO| {operation} handle=1 status=0 len=4 info=4\n"
        )
        checkpoints = [f"{phase} done"]
        run = dict(
            schema_version=1,
            scenario=phase,
            title_id="12345678",
            settings=dict(data_root=str(store), isolated_data=False, checkpoints=checkpoints),
            provenance=dict(xbe="game", exe="build", dll="runtime"),
            log=dict(batch_exit=0, checkpoints=[] if self.fail_save else checkpoints),
        )
        (folder / "summary.json").write_text(json.dumps(run))
        return 0

    def test_pair_uses_one_new_root_per_run_and_requires_shared_file(self) -> None:
        self.assertEqual(save_reload.check(self.plan, self.exe, self.root), 0)
        self.assertEqual(self.stores[0], self.stores[1])
        self.reload_file = "other.dat"
        with self.assertRaisesRegex(ValueError, "did not read"):
            save_reload.check(self.plan, self.exe, self.root)
        self.assertNotEqual(self.stores[0], self.stores[2])
        self.fail_save = True
        self.assertEqual(save_reload.check(self.plan, self.exe, self.root), 1)
        self.assertEqual(len(self.stores), 5)

    def test_pending_save_needs_matching_write_completion(self) -> None:
        log = self.root / "run.log"
        request = (
            'FIO| open path="U:\\slot" handle=1 status=0\n'
            "FIO| write tid=2 handle=1 len=16384 status=0x103 info=0xFFFFFFFF\n"
        )
        done = "FIO| write-completion tid=2 handle=1 wait=0 status=0 info=16384\n"
        for invalid in (
            "",
            done.replace("write-", "read-"),
            done.replace("tid=2", "tid=3"),
            done.replace("wait=0", "wait=258"),
            done.replace("status=0", "status=0xC0000008"),
        ):
            log.write_text(request + invalid)
            self.assertEqual(save_reload.transfers(log, "save"), {})
        log.write_text(request + done)
        self.assertEqual(save_reload.transfers(log, "save"), {"u:\\slot": 16384})

    def test_ignore_metadata_pending_failed_and_rewritten_files(self) -> None:
        log = self.root / "run.log"
        for name, extra, status in [
            ("SaveMeta.xbx", "", 0),
            ("slot", "FIO| write handle=1 status=0 len=4 info=4\n", 0),
            ("slot", "", 0x103),
            ("slot", "", 0xC0000008),
        ]:
            log.write_text(
                f'FIO| open path="U:\\{name}" handle=1 status=0\n'
                f"{extra}FIO| read handle=1 status={status} len=4 info=4\n"
            )
            self.assertEqual(save_reload.transfers(log, "reload"), {})

    def test_group_by_title_and_keep_control_signals_and_routes(self) -> None:
        rows = []
        for i, (title, status) in enumerate(
            [("A", "fail"), ("A", "fail"), ("B", "fail"), ("C", "pass")]
        ):
            folder = self.root / str(i)
            folder.mkdir()
            attempt = dict(name=title, status=status, attempt=1, summary="summary.json")
            data = dict(schema_version=1, attempts=[attempt])
            (folder / "batch.json").write_text(json.dumps(data))
            identity = dict(xbe=title, exe="build", dll="runtime")
            run = dict(
                schema_version=1,
                scenario=title,
                title_id=title,
                provenance=identity,
                log=dict(checkpoints=["boot"] if status == "fail" else ["boot", "race"]),
                settings=dict(checkpoints=["boot", "race"]),
            )
            (folder / "summary.json").write_text(json.dumps(run))
            (folder / "diagnosis.json").write_text(
                json.dumps(dict(provenance=identity, unimplemented_ordinals={"123": 50}))
            )
            rows.extend(triage_batch.collect(folder / "batch.json"))
        result = triage_batch.rank(rows)
        signal = result["signals"][0]
        self.assertEqual(signal["titles"], ["A", "B"])
        self.assertEqual(signal["failures"], 3)
        self.assertEqual(signal["passing_with_signal"], 1)
        self.assertEqual(result["routes"][0]["first_missing"], {"race": 2})
        with self.assertRaisesRegex(ValueError, "duplicate"):
            triage_batch.rank(rows + rows)

    def test_reject_batch_escape(self) -> None:
        batch = self.root / "batch.json"
        attempt = dict(name="x", attempt=1, status="fail", summary="../summary.json")
        batch.write_text(json.dumps(dict(schema_version=1, attempts=[attempt])))
        with self.assertRaisesRegex(ValueError, "within the batch"):
            triage_batch.collect(batch)
