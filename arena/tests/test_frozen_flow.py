import contextlib
import io
import json
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

from arena import gate, pool, runner


class FrozenFlowTest(unittest.TestCase):
    def test_pool_declaration_and_runner_agree_before_first_game(self):
        # 夹具在临时仓，程序文件只用来算指纹；不能用测试产生的盘面做正式赛。
        with tempfile.TemporaryDirectory() as tmp:
            root=Path(tmp)
            for name in ("arena/openings","tools","runs","bin"):
                (root/name).mkdir(parents=True)
            for src in (runner.ROOT/"arena").glob("*.py"):
                (root/"arena"/src.name).write_bytes(src.read_bytes())
            (root/"CMakeLists.txt").touch()
            (root/"tools/openings.txt").write_text("dev old 7 7 8 8 7 6 6 5\n")
            old=[dict(id="old",family="old",moves=[[7,7],[8,8],[7,6],[6,5]])]
            for name in ("development","smoke","challenger-probes"):
                runner.save(root/f"arena/openings/{name}.json",old)
            spec=dict(cwd="bin",threads=1,args=[])
            (root/"bin/candidate.exe").write_bytes(b"test candidate")
            (root/"bin/opponent.exe").write_bytes(b"test opponent")
            config=root/"profiles.json"
            runner.save(config,{"challenge":dict(spec,exe="candidate.exe",protocol="gomocup"),
                                "gomokuai-top":dict(spec,exe="opponent.exe",protocol="tcp-json",
                                                   preset="gomocup-scaled-v451")})
            screen,holdout=(root/"runs"/n for n in ("screen","holdout"))
            declaration,contract=root/"declaration.json",root/"contract.json"
            with patch.object(runner,"ROOT",root):
                pool.build("screen","smoke-screen",2,screen,root=root)
                gate.declare(config,"challenge","gomokuai-top",16,declaration)
                pool.build("holdout","smoke-holdout",16,holdout,root=root,screen=screen,freeze=declaration)
                gate.freeze(holdout/"openings.json",config,"challenge","gomokuai-top",contract)
                cmd=["runner","--black-first","challenge","--opponent","gomokuai-top","--openings",
                     str(holdout/"openings.json"),"--config",str(config),"--gate-contract",str(contract),"--run-id"]
                with patch.object(sys,"argv",cmd+["ok"]), patch.object(runner,"game",side_effect=StopIteration):
                    with self.assertRaises(StopIteration): runner.main()
                folder=root/"runs/ok"
                self.assertEqual((folder/"gate-contract.json").read_bytes(),contract.read_bytes())
                self.assertEqual((folder/"pool-manifest.json").read_bytes(),(holdout/"pool-manifest.json").read_bytes())
                gate.validate_contract(json.loads(contract.read_bytes()),json.loads((folder/"manifest.json").read_bytes()))
                (root/"bin/candidate.exe").write_bytes(b"different candidate")
                with patch.object(sys,"argv",cmd+["changed"]), contextlib.redirect_stderr(io.StringIO()):
                    with self.assertRaises(SystemExit): runner.main()
                self.assertFalse((root/"runs/changed").exists())
