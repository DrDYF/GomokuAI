"""显式区分历史无库基准与上游 Gomocup 档的等时映射。"""
def gomokuai_settings(preset, ms):
    seconds=ms/1000
    if preset not in ("legacy-no-book","gomocup-scaled-v451"):
        raise ValueError(f"unsupported GomokuAI preset: {preset}")
    top=preset=="gomocup-scaled-v451"
    return dict(time_limit=seconds,vcf_budget=seconds*.1,
                reserve_sec=seconds/15 if top else min(.05,seconds/10),
                qply=16,max_depth=40,enhanced=1,lmr=1,extend=1,proof_mode=0,book=int(top))
