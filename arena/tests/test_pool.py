import json
import tempfile
import unittest
from pathlib import Path

from arena.pool import History, acceptable, build, canonical, encoded, family_key, index_history, read_pool


class PoolTest(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.addCleanup(self.tmp.cleanup)
        self.root = Path(self.tmp.name)
        (self.root/"arena/openings").mkdir(parents=True)
        (self.root/"tools").mkdir()
        (self.root/"runs").mkdir()
        self.old = [(7, 7), (8, 7), (6, 6), (9, 8)]
        (self.root/"tools/openings.txt").write_text("old family 7 7 8 7 6 6 9 8\n")
        for filename in ("development.json", "smoke.json", "challenger-probes.json"):
            (self.root/"arena/openings"/filename).write_bytes(encoded([dict(id="old", moves=self.old)]))

    def make(self, name, kind="screen", count=4, seed="test-screen", **kwargs):
        folder = self.root/name
        meta, rows = build(kind, seed, count, folder, root=self.root, **kwargs)
        return folder, meta, rows

    def test_shape_has_no_orientation_origin_or_same_color_order(self):
        a = self.old + [(5, 7)]
        transformed = [(y+1, 14-x) for x, y in a]
        transformed[0], transformed[4] = transformed[4], transformed[0]
        self.assertEqual(canonical(a), canonical(transformed))
        b = a.copy()
        b[0], b[1] = b[1], b[0]
        self.assertNotEqual(canonical(a), canonical(b))
        self.assertNotEqual(family_key(a), family_key(transformed))
        h = History()
        h.add(a)
        self.assertTrue(h.contains(transformed))
        self.assertTrue(h.contains(self.old[:3] + [(8, 6)]))

    def test_quiet_filter(self):
        self.assertTrue(acceptable(self.old))
        self.assertFalse(acceptable(self.old[:3]))
        self.assertFalse(acceptable([(2, 7), (3, 7), (4, 8), (4, 6)]))
        self.assertFalse(acceptable([(7, 7), (8, 8), (8, 7), (6, 8), (10, 7)]))
        self.assertFalse(acceptable([(6, 7), (7, 7), (11, 8), (8, 6)]))

    def test_splits_repeatable_disjoint_and_frozen(self):
        screen, first, rows = self.make("screen")
        _, repeat, _ = self.make("repeat")
        self.assertEqual(first["openings_sha256"], repeat["openings_sha256"])
        freeze = self.root/"frozen.txt"
        freeze.write_bytes(b"candidate and protocol locked")
        opts = dict(kind="holdout", screen=screen, freeze=freeze, seed="keeper")
        folder, meta, hidden = self.make("blind", **opts)
        self.assertEqual(read_pool(folder, "holdout"), (meta, hidden))
        self.assertTrue({r["family"] for r in rows}.isdisjoint(r["family"] for r in hidden))
        self.assertTrue({canonical(r["moves"]) for r in rows}.isdisjoint(canonical(r["moves"]) for r in hidden))
        self.assertEqual(meta["screen_sha256"], first["openings_sha256"])
        self.assertIn(str((self.root/"tools/openings.txt").resolve()), meta["excluded_sources"])
        with self.assertRaises(FileExistsError):
            self.make("blind", **opts)
        with self.assertRaisesRegex(ValueError, "independent"):
            self.make("bad-seed", **{**opts, "seed": "test-screen"})
        with self.assertRaisesRegex(ValueError, "requires"):
            self.make("bad-freeze", kind="holdout", screen=screen, seed="keeper")
        (screen/"openings.json").write_text("[]")
        with self.assertRaisesRegex(ValueError, "invalid pool receipt"):
            self.make("bad-hash", **opts)
        self.assertFalse((self.root/"bad-hash").exists())

    def test_training_pool_preserves_match_families(self):
        from experiments.neural.dataset import development_openings
        folder, _, rows = self.make("runs/training", kind="training", count=500)
        self.assertEqual(rows, development_openings(folder/"openings.json"))
        self.assertEqual(len({row["family"] for row in rows}), 500)
        self.assertFalse(any(acceptable(row["moves"]) for row in rows))
        # 即使只有交换两枚黑子后才紧凑，也不能让训练集消耗比赛家族。
        self.assertFalse(acceptable([(4,7),(8,7),(6,7),(7,8)], "training"))
        with self.assertRaises(ValueError):
            read_pool(folder, "screen")
        with self.assertRaises(ValueError):
            read_pool(folder, "holdout")
        hist = index_history(self.root, [])
        self.assertTrue(all(row["family"] in hist.families for row in rows))

    def test_import_exclusions_and_strict_history(self):
        _, _, rows = self.make("scratch", count=1)
        row = rows[0]
        imported = self.root/"new.json"
        imported.write_bytes(encoded([dict(moves=self.old), dict(id="source-id", moves=row["moves"])]))
        _, meta, result = self.make("converted", count=1, source=imported)
        self.assertEqual(result[0]["name"], "source-id")
        self.assertIn("sha256", meta["input"])
        probe = self.root/"runs/probe"
        probe.mkdir()
        (probe/"probe-manifest.json").write_bytes(encoded(dict(opening=row)))
        with self.assertRaisesRegex(ValueError, "0/1"):
            self.make("reused-probe", count=1, source=imported)
        (probe/"probe-manifest.json").write_text("{}")
        with self.assertRaisesRegex(ValueError, "cannot index"):
            self.make("bad-history")
        self.assertFalse((self.root/"bad-history").exists())

    def test_teacher_receipt_gui_variation_legacy(self):
        history = self.root/"runs/teacher"
        history.mkdir()
        (history/"teacher-manifest.json").write_text("{}")
        (history/"labels.jsonl").write_text(json.dumps(dict(history=self.old))+"\n")
        match = self.root/"runs/match"
        game = match/"game-0001"
        game.mkdir(parents=True)
        (match/"manifest.json").write_bytes(encoded(dict(schedule=[dict(moves=[])])))
        (game/"receipt.json").write_bytes(encoded(dict(history=self.old)))
        records = self.root/".local/build/records"
        records.mkdir(parents=True)
        (records/"gui.txt").write_text(
            "gomoku-record 1\nmove 1 1 7 7 B\nmove 2 2 8 7 W\nmove 3 3 6 6 B\n"
            "undo 4 1\nmove 5 3 7 9 B\nend 6 reset\n")
        h = index_history(self.root, [])
        self.assertTrue(h.contains(self.old))
        self.assertIn(family_key([(7,7), (8,7), (7,9)]), h.families)
        self.assertEqual({v["kind"] for v in h.sources.values()},
                         {"openings", "legacy", "teacher", "schedule", "receipt", "gui"})
        bad = self.root/"unknown.txt"
        bad.write_text("bad row 7 7 6\n")
        with self.assertRaisesRegex(ValueError, "invalid legacy"):
            index_history(self.root, [bad])

    def test_match_with_frozen_pool_receipt_retires_schedule_and_played_board(self):
        match = self.root/"runs/formal"
        game = match/"game-0001"
        game.mkdir(parents=True)
        start = [(7, 7), (7, 9), (6, 8)]
        played = [*start, (5, 7), (8, 8)]
        (match/"manifest.json").write_bytes(encoded(dict(schedule=[dict(moves=start)])))
        (match/"pool-manifest.json").write_bytes(encoded(dict(kind="holdout")))
        (game/"receipt.json").write_bytes(encoded(dict(history=played)))
        indexed = index_history(self.root, [])
        self.assertEqual(indexed.sources[str((match/"manifest.json").resolve())]["kind"], "schedule")
        self.assertEqual(indexed.sources[str((game/"receipt.json").resolve())]["kind"], "receipt")
        self.assertIn(family_key(start), indexed.families)
        self.assertIn(canonical(played), indexed.positions)


if __name__ == "__main__":
    unittest.main()
