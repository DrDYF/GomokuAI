import json
import unittest
from arena import gate
from arena.runner import ROOT


class ValueGateTests(unittest.TestCase):
    def test_value_and_policy_cannot_be_interchanged(self):
        lock=json.loads((ROOT/"references/rapfi/lock.json").read_bytes())
        deps=[gate.RAPFI_EXE,*gate.RAPFI_DEPS]
        rapfi=dict(args=[],exe=deps[0],protocol="gomocup",info=gate.RAPFI_INFO,files=deps[1:],
                   hashes={s:lock["runtime"][s] for s in deps})
        h="a"*64
        model=f"models/{h}.bin"
        value=dict(cwd="C:/test",args=["--profile","challenge","--nn","off","--value-model",model,
                   "--value-scale","3000","--value-share","30","--value-backend","incremental"],protocol="gomocup",
                   exe="gomoku_neural.exe",info=["rule 0","thread_num 1"],files=[model],hashes={"C:/test/"+model:h})
        plan=dict(profiles={"rapfi":rapfi,"value-inc-frozen":value})
        self.assertEqual(gate.rapfi_version(plan,"value-inc-frozen")["model_sha256"],h)
        value["args"][7]="0"
        with self.assertRaises(ValueError): gate.rapfi_version(plan,"value-inc-frozen")
        value["args"][7]="3000"
        value["hashes"]["C:/test/"+model]="b"*64
        with self.assertRaises(ValueError): gate.rapfi_version(plan,"value-inc-frozen")

    def test_actual_value_calls_not_policy_load(self):
        msg=("MESSAGE neural mode=off loaded=0 value_loaded=1 value_backend=incremental value_scale=3000 "
             "value_share=30 value_fail=0 value_calls=54 value_hits=1 value_skips=9 value_us=500")
        self.assertEqual(gate.value_notice(msg),54)
        for bad in (msg+" value_scale=0",msg.replace("incremental","full"),msg.replace("value_fail=0","value_fail=1"),
                    msg.replace("value_loaded=1","loaded=1"),msg.replace("value_calls=54","value_calls=-1")):
            with self.assertRaises(ValueError): gate.value_notice(bad)
