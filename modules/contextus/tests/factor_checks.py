"""Exercise the composition gate independently of embedding quality."""
from factorized import config, sys, json, Path
from memoria_scores import worker
from tempfile import TemporaryDirectory


def run(binary):
    cfg = config()
    factors = cfg["factors"]
    cfg["rules"] = dict(schema_version=1, packs=factors["packs"][-1:], gates=factors["gates"][-1:])
    with TemporaryDirectory() as tmp:
        path=Path(tmp)/"check.json"
        path.write_text(json.dumps(cfg))
        with worker(binary,path) as call:
            for op,status,expected in [
                ("ask","requested","ask_code"), ("request","requested","ask_code"),
                ("inform","available","give_code"), ("inform","unknown",None),
                ("inform","uncertain",None), ("prohibit","restricted",None),
                ("ask","available",None), ("inform","requested",None)]:
                hits,=call("rules","check",dict(operator=op,information=status,topic="code"))
                assert [k.split(".")[1] for k in hits if k.startswith("p2.")] == ([expected] if expected else [])
            print(call("factors","saya tidak tahu id proyek jati.",{}))
            print("8 composition checks passed")


if __name__=="__main__":
    run(sys.argv[1])
