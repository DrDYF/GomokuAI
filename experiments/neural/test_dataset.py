import json
from pathlib import Path
import tempfile
import unittest
from unittest.mock import patch

from arena.pool import family_key
from arena.protocol import ProtocolError
from arena.runner import ROOT,sha
from experiments.neural import dataset


def raw():
    grid=[["0"]*15 for _ in range(15)]
    grid[4][9]="0.25"
    grid[5][11]="0.50"
    return "\n".join(["symmetry 0","whiteWin 0.45","whiteLoss 0.51","noResult 0.04","policy",
                      *[" ".join(row) for row in grid],"policyPass 0.25"])


class Output:
    def __init__(self,side):
        self.side=side
        self.calls=[]

    def ask(self,cmd,deadline):
        self.calls.append(cmd)
        if cmd=="showboard": return "test\nNext player: "+self.side
        if cmd=="kata-raw-nn 0": return raw()
        return ""


def seed(name,moves):
    return dict(id=name,family="user-label",moves=moves)


def store(path,obj):
    path.parent.mkdir(parents=True,exist_ok=True)
    path.write_text(json.dumps(obj),encoding="utf-8")


class DatasetTests(unittest.TestCase):
    def setUp(self):
        self.temp=tempfile.TemporaryDirectory()
        self.addCleanup(self.temp.cleanup)
        self.root=Path(self.temp.name)
        self.moves=[[7,7],[8,7],[6,8],[8,6]]
        self.file=self.root/"development.json"
        for s in ("smoke","challenger-probes"):
            f=ROOT/f"arena/openings/{s}.json"
            store(self.root/f"arena/openings/{s}.json",dataset.read(f))
        store(self.file,[seed("a",self.moves)])

    def test_relative_side_and_row_order(self):
        for h in (self.moves,self.moves[:3]):
            side=("black","white")[len(h)%2]
            g=Output(side.capitalize())
            out=dataset.query(g,dict(history=h,side=side))
            self.assertEqual(g.calls[0],"clear_board")
            self.assertEqual(g.calls[1],"play B H8")
            self.assertEqual(g.calls[-2:],["showboard","kata-raw-nn 0"])
            self.assertEqual(len(out["policy"]),225)
            self.assertAlmostEqual(out["policy"][4*15+9],1/3)
            self.assertAlmostEqual(out["policy"][5*15+11],2/3)
            self.assertAlmostEqual(sum(out["policy"]),1.)
            for x,y in h: self.assertEqual(out["policy"][y*15+x],0.)
            self.assertAlmostEqual(out["teacher_white_value"],-.06)
        with self.assertRaises(ProtocolError):
            dataset.query(Output("White"),dict(history=self.moves,side="black"))
        with self.assertRaises(ValueError):
            dataset.query(Output("White"),dict(history=[*self.moves,[9,4]],side="white"))

    def test_symmetry_duplicates_and_explicit_exclusion(self):
        copy=[[14-y,x] for x,y in self.moves]
        store(self.file,[seed("a",self.moves),seed("b",copy)])
        rows,meta=dataset.select([], [self.file], [], [], self.root)
        self.assertEqual(len(rows),1)
        self.assertEqual(rows[0]["family"],family_key(self.moves))
        self.assertEqual(meta["skipped"]["duplicate_board"],1)
        extra=self.root/"foreign.json"
        store(extra,[seed("forbidden",copy)])
        with self.assertRaisesRegex(ValueError,"重合"): dataset.select([], [self.file], [], [extra],self.root)

    def test_refuses_gate_fixture_and_official_families(self):
        run=self.root/"runs/match"
        store(run/"manifest.json",dict(gate_contract_sha256="ignored",schedule=[dict(moves=self.moves)]))
        with self.assertRaisesRegex(ValueError,"重合"):
            dataset.select([], [self.file], [], [], self.root)
        with self.assertRaisesRegex(ValueError,"正式赛"):
            dataset.select([run], [], [6], [], self.root)
        with self.assertRaisesRegex(ValueError,"重合"):
            dataset.select([], [self.root/"arena/openings/smoke.json"], [], [], self.root)
        pool=self.root/"external"
        store(pool/"openings.json",[seed("a",self.moves)])
        store(pool/"pool-manifest.json",{"schema":1,"kind":"holdout"})
        with self.assertRaises(ValueError): dataset.development_openings(pool/"openings.json")

    def test_teacher_failure_never_creates_completion_manifest(self):
        out=self.root/"incomplete"
        out.mkdir()
        def provider(row):
            if row["fail"]: raise ProtocolError("test stop")
            return row
        with self.assertRaises(ProtocolError):
            dataset.write_rows(out,[{"fail":False},{"fail":True}],provider)
        self.assertEqual(len((out/"samples.jsonl").read_bytes().splitlines()),1)
        self.assertFalse((out/"dataset.json").exists())
        with self.assertRaises(FileExistsError): dataset.build([],[],[],[],out)

    def test_skip_illegal_measurement_before_contacting_teacher(self):
        d=self.root/"run"
        ref=self.root/"arena/openings/development.json"
        store(ref,[seed("a",self.moves)])
        store(d/"manifest.json",dict(schedule=[seed("a",self.moves)],
                                     openings_source=str(ref),openings_sha256=sha(ref)))
        with patch.object(dataset,"audit",return_value={"all_played":False}):
            with self.assertRaisesRegex(ValueError,"不完整"):
                dataset.select([d],[],[5],[],self.root)

    def test_export_blacklist_all_families_and_no_overwrite(self):
        data=self.root/"data"
        data.mkdir()
        row=dict(history=self.moves,family=family_key(self.moves))
        dataset.write_rows(data,[row],lambda r:r)
        store(data/"dataset.json",dict(schema=1,kind="katagomo-policy-dataset",count=1,
                                       samples_sha256=sha(data/"samples.jsonl")))
        banned=self.root/"excluded.json"
        self.assertEqual(dataset.export_exclusion(data,banned),1)
        with self.assertRaisesRegex(ValueError,"重合"):
            dataset.select([], [self.file], [], [banned], self.root)
        with self.assertRaises(FileExistsError): dataset.export_exclusion(data,banned)
        (data/"samples.jsonl").write_text("{}")
        with self.assertRaisesRegex(ValueError,"指纹"): dataset.export_exclusion(data,self.root/"unused.json")
