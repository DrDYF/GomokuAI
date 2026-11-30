import copy
import hashlib
import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from arena.gate import (bootstrap, declare, digest, freeze, grade, profile_digest, scheduled_seeds,
                        tally, validate_contract)
from arena.opponents import gomokuai_settings
from arena.runner import CONFIG, ROOT, save


def profile(name, directory, proto="gomocup"):
    return dict(protocol=proto, cwd=str(directory), exe=name, args=[], threads=1,
                command=[str(directory / name)], hashes={str(directory / name): "4" * 64})


def schedule(seeds):
    return [dict(**s, black=a, white=b) for s in seeds for a, b in
            (("challenge", "gomokuai-top"), ("gomokuai-top", "challenge"))]


def fake_result(run, plan, number, row):
    # 一着成五即可测试完整证据链，不启动也不冒充真实比赛。
    moves = row["moves"]
    point = [8, 7]
    raw, cmd = "8,7", None
    if plan["profiles"][row["black"]]["protocol"] == "tcp-json":
        grid = [[0] * 15 for _ in range(15)]
        for i, (x,y) in enumerate(moves):
            grid[y][x] = 1 + i % 2
        cmd = json.dumps(dict(type="compute", board=grid, player=1, rules="free", id=len(moves)+1,
                              **gomokuai_settings("gomocup-scaled-v451", 59250)))
        raw = json.dumps(dict(type="move", id=len(moves)+1, x=7, y=8, idx=113))
    else:
        cmd = "\n".join(["INFO timeout_turn 59250", "BOARD",
                         *[f"{x},{y},{1+i%2}" for i,(x,y) in enumerate(moves)], "DONE"])
    game = run / f"game-{number:04}"
    game.mkdir()
    (game / "black.wire.jsonl").write_text("\n".join(map(json.dumps, [["in", 13, cmd], ["out", 15, raw]])))
    (game / "turns.jsonl").write_text(json.dumps(dict(ply=len(moves)+1, side="black", start_ns=10,
                                                      arrival_ns=15, wall_ns=5, raw=raw, move=point)))
    save(game / "receipt.json", dict(status="played", result="black", offender=None, history=moves+[point],
                                     files={p.name: hashlib.sha256(p.read_bytes()).hexdigest() for p in game.iterdir()}))


class GateTests(unittest.TestCase):
    def test_family_equal_color_and_draw(self):
        seeds = [dict(id=i, family=f, moves=[]) for i,f in (("1","common"),("2","common"),("3","rare"))]
        out = tally(seeds, schedule(seeds), ["black", "white", "black", "white", "white", "draw"], "challenge")
        self.assertEqual(out["family_score"], .625)
        self.assertEqual(out["candidate_by_color"]["black"], dict(wins=2, losses=1, draws=0, family_score=.5))
        self.assertEqual(out["candidate_by_color"]["white"], dict(wins=2, losses=0, draws=1, family_score=.75))
        self.assertEqual(out["board_results"], dict(black=2, white=3, draw=1))
        self.assertEqual(out["ci95_family_bootstrap"], [.25, 1.])
        self.assertEqual(bootstrap([.25, .6, .8]), bootstrap([.25, .6, .8]))
        self.assertIsNone(bootstrap([1.]))

    def test_digest_travels_but_configuration_cannot_drift(self):
        original = profile("sample.exe", Path("C:/one"), "tcp-json")
        relocated = profile("sample.exe", Path("D:/two"), "tcp-json")
        self.assertEqual(profile_digest(original, 59250), profile_digest(relocated, 59250))
        relocated["preset"] = "gomocup-scaled-v451"
        self.assertNotEqual(profile_digest(original, 59250), profile_digest(relocated, 59250))
        relocated["command"] += ["--other"]
        with self.assertRaises(ValueError):
            profile_digest(relocated, 59250)

    def plan(self, root, seeds):
        a, b = profile("a.exe", root), profile("b.exe", root, "tcp-json")
        b["preset"] = "gomocup-scaled-v451"
        return dict(schema=1, rules="freestyle15", request_ms=59250, budget_ms=60000, threads=1,
                    profiles={"challenge": a, "gomokuai-top": b}, schedule=schedule(seeds),
                    config_sha256="2"*64, openings_sha256="3"*64)

    def test_real_reaudit_ignores_stale_summary(self):
        seed = json.loads((ROOT/"arena/openings/smoke.json").read_bytes())[0]
        with tempfile.TemporaryDirectory() as tmp:
            run = Path(tmp)
            plan = self.plan(run, [seed])
            save(run/"manifest.json", plan)
            save(run/"summary.json", dict(all_played=True, result="white"))
            for n,row in enumerate(plan["schedule"], 1):
                fake_result(run, plan, n, row)
                if n == 1:
                    with self.assertRaisesRegex(ValueError, "不完整"):
                        grade(run)
            self.assertEqual(grade(run)["status"], "diagnostic_only")
            self.assertEqual(grade(run)["family_score"], .5)
            rec = run/"game-0001/receipt.json"
            data = json.loads(rec.read_bytes())
            data["result"] = "white"
            rec.write_text(json.dumps(data))
            with self.assertRaisesRegex(ValueError, "false result"):
                grade(run)

    def test_pair_validation(self):
        seeds = [dict(id=i, family=i, moves=[]) for i in ("a","b")]
        plan = self.plan(Path("C:/fake"), seeds)
        plan["schedule"][2]["black"] = "other"
        with self.assertRaises(ValueError): scheduled_seeds(plan)
        plan = self.plan(Path("C:/fake"), seeds)
        for row in plan["schedule"]: row["black"] = row["white"] = "challenge"
        with self.assertRaises(ValueError): scheduled_seeds(plan)

    def test_frozen_gate_checks_family_settings_and_colors(self):
        from arena.pool import family_key
        seeds = {}
        for x in range(15):
            for y in range(4):
                moves = [[4,7],[x,y],[6,7],[3,7],[7,7],[14,10],[5,7],[14,12]]
                fam = family_key(moves)
                seeds.setdefault(fam, dict(id=str(len(seeds)), family=fam, moves=moves))
        rows = list(seeds.values())[:16]
        self.assertEqual(len(rows), 16)
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            plan = self.plan(root, rows)
            src = root / "openings.json"
            save(src, rows)
            plan["openings_sha256"] = hashlib.sha256(src.read_bytes()).hexdigest()
            plan["config_sha256"] = hashlib.sha256(CONFIG.read_bytes()).hexdigest()
            path = root / "gate-contract.json"
            declaration = root / "before-holdout.json"
            with patch("arena.runner.engine_profiles", return_value=plan["profiles"]):
                terms = declare(CONFIG, "challenge", "gomokuai-top", 16, declaration)
                plan["arena_sha256"] = terms["arena_sha256"]
                receipt = dict(openings_sha256=plan["openings_sha256"], freeze=str(declaration),
                               freeze_sha256=hashlib.sha256(declaration.read_bytes()).hexdigest())
                save(root / "pool-manifest.json", receipt)
                with patch("arena.pool.read_pool", return_value=(receipt, rows)):
                    with self.assertRaisesRegex(ValueError, "预声明"):
                        freeze(src, CONFIG, "challenge", "gomokuai-top", path, minimum_score=.57)
                    candidate = plan["profiles"]["challenge"]
                    with patch("arena.runner.engine_profiles", return_value={
                            "deep":candidate, "gomokuai-top":plan["profiles"]["gomokuai-top"]}):
                        with self.assertRaisesRegex(ValueError, "预声明"):
                            freeze(src, CONFIG, "deep", "gomokuai-top", path)
                    with patch.dict(candidate["hashes"], {str(root/"a.exe"): "5"*64}):
                        with self.assertRaisesRegex(ValueError, "预声明"):
                            freeze(src, CONFIG, "challenge", "gomokuai-top", path)
                    self.assertFalse(path.exists())
                    contract = freeze(src, CONFIG, "challenge", "gomokuai-top", path, declaration=declaration)
                    with self.assertRaises(FileExistsError):
                        freeze(src, CONFIG, "challenge", "gomokuai-top", path)
            plan["gate_contract_sha256"] = hashlib.sha256(path.read_bytes()).hexdigest()
            save(root/"manifest.json", plan)
            for n,row in enumerate(plan["schedule"], 1): fake_result(root, plan, n, row)
            report = grade(root)
            self.assertEqual(report["status"], "below_statistical_gate")
            self.assertTrue(report["all_pairs_tied"])
            self.assertEqual(report["tied_pairs"], report["pairs"])
            self.assertEqual(report["candidate_by_color"]["white"]["losses"], 16)
            self.assertEqual(report["ci95_family_bootstrap"], [.5, .5])
            drift = copy.deepcopy(plan)
            drift["profiles"]["challenge"]["hashes"][str(root/"a.exe")] = "f"*64
            with self.assertRaisesRegex(ValueError, "指纹"):
                validate_contract(contract, drift)
            changed = copy.deepcopy(plan)
            changed["arena_sha256"]["audit.py"] = "e" * 64
            with self.assertRaisesRegex(ValueError, "裁判"):
                validate_contract(contract, changed)
            forged = copy.deepcopy(plan)
            for item in forged["schedule"][:2]: item["family"] = "made-up"
            bad = dict(contract, schedule_sha256=digest(scheduled_seeds(forged)[2]))
            with self.assertRaisesRegex(ValueError, "家族标识"):
                validate_contract(bad, forged)
            (root / "pool-manifest.json").write_bytes(b"{}")
            with self.assertRaisesRegex(ValueError, "留出池清单"):
                grade(root)
            path.write_bytes(path.read_bytes() + b"\n")
            with self.assertRaisesRegex(ValueError, "合同指纹"):
                grade(root)


if __name__ == "__main__":
    unittest.main()
