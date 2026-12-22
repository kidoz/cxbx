# SPDX-License-Identifier: MIT
"""Check regression evidence independently of the local SDK and guest binaries."""

import json
import sys
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))

import bisect_regression
import check_stability
import compatibility
import regression_gate
import run_title


class StabilityTests(unittest.TestCase):
    def setUp(self) -> None:
        temp = tempfile.TemporaryDirectory()
        self.addCleanup(temp.cleanup)
        self.root = Path(temp.name)

    def test_guest_timeouts_distinguish_startup_from_probe_hang(self) -> None:
        row = {"expect": "reboot", "checkpoints": ["#result demo verdict=PASS"]}
        log: compatibility.Row = {"guest_started": True, "checkpoints": []}
        run = {"log": log, "missed_deadline": True}
        self.assertEqual(compatibility.assess(row, run), "inconclusive")
        log["probe_started"] = "demo"
        self.assertEqual(compatibility.assess(row, run), "fail")
        log.pop("probe_started")
        log["batch_exit"] = 0xC0000005
        self.assertEqual(compatibility.assess(row, run), "fail")
        log.pop("batch_exit")
        log["fatal_messages"] = ["guest crashed"]
        self.assertEqual(compatibility.assess(row, run), "fail")

    def test_sampler_ignores_replaced_guest(self) -> None:
        with (
            patch.object(run_title, "child_guest_pid", return_value=99),
            patch("run_title.subprocess.run") as sample,
        ):
            info = run_title.sample_hang(self.root, 10, 11, "default.exe", "deadline")
            self.assertEqual(info["status"], "guest unavailable")
            sample.assert_not_called()

    def test_stability_rejects_lost_checks_or_a_different_build(self) -> None:
        xbe = self.root / "probes/demo/bin/default.xbe"
        rows = [{"name": "demo", "argv": [str(xbe)]}]
        identity = {"exe": "a", "dll": "b", str(xbe): "c"}
        (self.root / "summary.json").write_text(
            json.dumps({"provenance": {"exe": "a", "dll": "b", "xbe": "c"}})
        )
        expected = "#result demo verdict=PASS checks=3 fail=0\n"
        golden = self.root / "golden/cxbx/demo.golden"
        golden.parent.mkdir(parents=True)
        golden.write_text(expected)
        with patch("compat_dashboard.write") as render:
            for dll, log, code in (
                ("b", expected, 0),
                ("b", expected.replace("3", "2"), 1),
                ("other", expected, 2),
            ):
                identity["dll"] = dll
                (self.root / "run.log").write_text("XT| " + log)
                data = {"attempts": [{"name": "demo", "status": "pass", "summary": "summary.json"}]}
                self.assertEqual(check_stability.audit(self.root, data, rows, identity), code)
            self.assertEqual(render.call_count, 2)

    def test_impact_prioritizes_native_games_and_retains_hle_controls(self) -> None:
        nv = regression_gate.impact(["src/cxbx/src/hw/nv2a/draw.cpp"])
        self.assertIn("d3d-tex-swizzle", nv["probes"])
        self.assertIn("nv2a-filter", nv["probes"])
        self.assertNotIn("ds-tone", nv["probes"])
        self.assertEqual(
            {game["name"] for game in nv["games"] if game["priority"] == "primary"},
            {"samurai-shodown-v", "kof2002", "nfs-underground"},
        )
        d3d = regression_gate.impact(["hle/d3d8/draw.cpp"])
        self.assertEqual(
            {game["name"] for game in d3d["games"] if game["priority"] == "control"},
            {"kof2002", "nfs-underground"},
        )
        self.assertIn("ds-tone", regression_gate.impact(["src/audio/mix.h"])["probes"])
        self.assertEqual(len(regression_gate.impact(["meson.build"])["probes"]), 25)
        self.assertFalse(regression_gate.impact(["README.md"])["games"])

    def test_bisect_preserves_first_frame_and_rejects_partial_host_evidence(self) -> None:
        gate = self.root / "gate-a"
        gate.mkdir()
        (gate / "tests.json").write_text('["host-x","host-y"]')
        results = self.root / "meson-logs/gate-a.json"
        results.parent.mkdir()
        results.write_text('{"name":"cxbx:host-x","result":"FAIL"}\n')
        self.assertEqual(bisect_regression.failure(gate), [])
        with results.open("a") as out:
            out.write('{"name":"cxbx:host-y","result":"OK"}\n')
        self.assertEqual(bisect_regression.failure(gate), [{"test": "host-x"}])
        attempt = {
            "name": "demo",
            "attempt": 1,
            "outcome": "reboot",
            "status": "different",
            "comparison": {"changes": {"visual": {}}, "first_frame": 0},
        }
        (gate / "batch.json").write_text(json.dumps({"attempts": [attempt]}))
        self.assertEqual(bisect_regression.failure(gate)[0]["frame"], 0)
