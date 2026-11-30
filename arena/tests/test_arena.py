import json
import os
from pathlib import Path
import sys
import tempfile
import unittest

from arena.audit import audit
from arena.endgame import fixture
from arena.rules import Position, openings
from arena.runner import ROOT, game, save
from arena.teacher import point, vertex
from arena.opponents import gomokuai_settings
from arena.probe import before_move


class ArenaTests(unittest.TestCase):
    def test_target_preset(self):
        top=gomokuai_settings("gomocup-scaled-v451",59250)
        self.assertEqual((top["book"],top["reserve_sec"],top["vcf_budget"],top["time_limit"]),
                         (1,3.95,5.925000000000001,59.25))
        self.assertEqual((top["max_depth"],top["qply"],top["proof_mode"]),(40,16,0))
        self.assertEqual(gomokuai_settings("legacy-no-book",59250)["book"],0)
        with self.assertRaises(ValueError): gomokuai_settings("unknown",60000)

    def test_freestyle(self):
        history=[[1,3],[1,0],[2,3],[3,0],[3,3],[5,0],[5,3],[7,0],[6,3],[9,0],[4,3]]
        self.assertEqual(Position(history).result,"black")
        for moves in (history+[[8,8]], [[0,0],[0,0]], [[15,1]], [[True,0]]):
            with self.assertRaises(ValueError): Position(moves)
        end=fixture()[0]["moves"]
        self.assertEqual(len(end),217)
        self.assertIsNone(Position(end).result)

    def test_gtp_coordinates(self):
        for x in range(15):
            for y in range(15): self.assertEqual([x,y],point(vertex((x,y))))
        self.assertEqual(point("J1"),[8,14])
        with self.assertRaises(RuntimeError): point("I7")

    def config(self,folder,seed,profiles,ms):
        names=list(profiles)
        rows=[dict(**seed,black=a,white=b) for a,b in (names,names[::-1])]
        save(folder/"manifest.json",dict(schema=1,rules="freestyle15",threads=1,schedule=rows,
             budget_ms=ms,request_ms=ms-10,profiles=profiles))
        return rows

    def test_real_board_replay_and_tampering(self):
        exe=Path(os.environ.get("GOMOKU_TEST_PBRAIN",ROOT/".local/build/gomoku_pbrain.exe"))
        if not exe.is_file(): self.skipTest("build gomoku_pbrain for protocol integration")
        with tempfile.TemporaryDirectory() as tmp:
            folder=Path(tmp)
            profile=dict(command=[str(exe)],cwd=str(exe.parent),protocol="gomocup")
            peers=dict(a=profile,b=profile)
            seed=openings(ROOT/"arena/openings/smoke.json")[1]
            rows=self.config(folder,seed,peers,3000)
            for i,r in enumerate(rows,1): game(folder/f"game-{i:04}",r,peers,3000,2990)
            self.assertEqual(audit(folder)["played_colors"],{"white":2})
            ply=len(seed["moves"])+1
            case,origin=before_move(folder,2,ply)
            self.assertEqual(case["moves"],seed["moves"])
            self.assertEqual((origin["side"],origin["engine"],origin["played"]),("white","a",[3,9]))
            with self.assertRaises(ValueError): before_move(folder,2,ply-1)
            with self.assertRaises(ValueError): before_move(folder,2,ply+1)
            rec=folder/"game-0001/receipt.json"
            data=json.loads(rec.read_bytes())
            data["result"]="black"
            rec.write_text(json.dumps(data))
            with self.assertRaisesRegex(ValueError,"false result"): audit(folder)

    def test_process_faults_not_strength(self):
        code=("import sys,time\nfor line in sys.stdin:\n"
              " if line.startswith('START'): print('OK',flush=True)\n"
              " if line.strip()=='DONE':\n"
              "  if sys.argv[1]=='slow': time.sleep(.5)\n"
              "  print('4,7' if sys.argv[1]=='bad' else 'huh',flush=True)\n")
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)
            for mode,reason in (("slow","timeout"),("bad","illegal"),("wrong","error")):
                folder=root/mode
                folder.mkdir()
                profile=dict(command=[sys.executable,"-u","-c",code,mode],cwd=tmp,protocol="gomocup")
                peers=dict(a=profile,b=profile)
                seed=openings(ROOT/"arena/openings/smoke.json")[0]
                rows=self.config(folder,seed,peers,100)
                r=game(folder/"game-0001",rows[0],peers,100,90)
                self.assertEqual(r["status"],reason)
                self.assertEqual(audit(folder)["missing"],[2])
                self.assertEqual(audit(folder)["completed_pairs"],0)
