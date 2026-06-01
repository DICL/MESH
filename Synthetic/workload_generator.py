#!/usr/bin/env python3
import subprocess
import argparse
from pathlib import Path
import numpy as np

# -------- fast gaussian probs (no SciPy) --------
def build_probs_64_gaussian(n_peaks: int, scale: float, seed: int | None = None):
    if seed is not None:
        np.random.seed(seed)
    n_bits = 64
    region_size = n_bits // n_peaks
    probs = np.zeros(n_bits, dtype=np.float64)
    dom_regions = np.random.randint(0, 2, size=n_peaks, dtype=np.uint8)
    for d in range(n_peaks):
        start = d * region_size
        end = n_bits if d == n_peaks - 1 else (d + 1) * region_size
        center = (start + end - 1) / 2.0
        xs = np.arange(start, end, dtype=np.float64)
        pdf_norm = np.exp(-0.5 * ((xs - center) / scale) ** 2)
        probs[start:end] = 0.5 + 0.5 * pdf_norm
    dom_bits = np.empty(64, dtype=np.uint8)
    for d in range(n_peaks):
        start = d * region_size
        end = 64 if d == n_peaks - 1 else (d + 1) * region_size
        dom_bits[start:end] = dom_regions[d]
    return probs, dom_regions, dom_bits

# -------- batch key generation --------
def gen_keys_batch(probs_bits: np.ndarray, dom_bits: np.ndarray, batch_size: int, rng: np.random.Generator) -> np.ndarray:
    U = rng.random((batch_size, 64), dtype=np.float64)
    take_dom = U < probs_bits
    bits = np.where(take_dom, dom_bits, 1 - dom_bits).astype(np.uint8)
    weights = (1 << np.arange(64, dtype=np.uint64))
    keys = (bits.astype(np.uint64) * weights).sum(axis=1, dtype=np.uint64)
    return keys

# -------- mix parsing / rounding --------
def parse_mix(s: str) -> dict:
    items = [p.strip() for p in s.split(",") if p.strip()]
    out = {}
    for it in items:
        k, v = it.split("=", 1)
        out[k.strip().lower()] = float(v.strip().replace("%", ""))
    out.setdefault("insert", 0.0)
    out.setdefault("read", 0.0)
    out.setdefault("delete", 0.0)
    total = out["insert"] + out["read"] + out["delete"]
    if abs(total - 100.0) > 1e-6:
        raise ValueError(f"Mix must sum to 100, got {total}")
    return out

def split_counts(total_ops: int, mix: dict) -> dict:
    pairs = list(mix.items())
    base = {k: int(total_ops * pct / 100.0) for k, pct in pairs}
    used = sum(base.values())
    remain = total_ops - used
    if remain > 0:
        for k, _ in sorted(pairs, key=lambda kv: -kv[1]):
            if remain == 0:
                break
            base[k] += 1
            remain -= 1
    return base

# -------- progress --------
def progress_tick(phase: str, done: int, total: int, last_mark: int) -> int:
    if total <= 0:
        return last_mark
    pct = int((done * 100) / total)
    next_mark = ((last_mark // 10) + 1) * 10
    if pct >= next_mark:
        width = 30
        filled = int(round((next_mark / 100) * width))
        bar = "█" * filled + "░" * (width - filled)
        print(f"[{phase}] {next_mark:3d}% |{bar}| ({done:,}/{total:,})", flush=True)
        return next_mark
    return last_mark

# -------- filename helpers --------
def fmt_ops(n: int) -> str:
    """1_000 -> '1K', 1_000_000 -> '1M'"""
    if n % 1_000_000 == 0 and n != 0:
        return f"{n // 1_000_000}M"
    if n % 1_000 == 0 and n != 0:
        return f"{n // 1_000}K"
    return str(n)

def main():
    ap = argparse.ArgumentParser(description="64-bit multi-peak Gaussian key workload (vectorized, streaming).")
    ap.add_argument("--peaks", "-p", type=int, required=True)
    ap.add_argument("--scale", "-s", type=float, required=True)

    ap.add_argument("--ops", "-n", type=int, default=None, help="(legacy) total ops; LOAD uses this, RUN splits this by --mix")

    ap.add_argument("--load-ops", type=int, default=None, help="number of INSERTs in LOAD phase")
    ap.add_argument("--run-ops", type=int, default=None, help="total ops in RUN phase (READ/INSERT/DELETE split by --mix)")

    ap.add_argument("--mix", "-m", type=str, required=True, help='ratio for RUN, e.g. "insert=50,read=40,delete=10"')
    
    ap.add_argument("--negative", action="store_true", help="if set, READs are negative (keys not present in LOAD)")

    ap.add_argument("--seed", type=int, default=None)
    ap.add_argument("--batch", type=int, default=1_000_000, help="keys per batch for generation")
    ap.add_argument("--keep-keys", action="store_true", help="(optional) keep temp .keys file")
    args = ap.parse_args()

    # precompute probabilities & dominant bits
    probs, dom_regions, dom_bits = build_probs_64_gaussian(args.peaks, args.scale, seed=args.seed)
    rng = np.random.default_rng(args.seed if args.seed is not None else None)

    # show per-peak probs (compact)
    print(f"# 64-bit / peaks={args.peaks} / scale={args.scale} / seed={args.seed}")
    region_size = 64 // args.peaks
    for d in range(args.peaks):
        s = d * region_size
        e = 64 if d == args.peaks - 1 else (d + 1) * region_size
        print("Peak", d + 1, ":", " ".join(f"{p:.4f}" for p in probs[s:e]))

    mix = parse_mix(args.mix)
    insert_pct = int(round(mix.get("insert", 0)))
    read_pct   = int(round(mix.get("read", 0)))
    delete_pct = int(round(mix.get("delete", 0)))

    if args.load_ops is not None or args.run_ops is not None:
        load_n = int(args.load_ops if args.load_ops is not None else 0)
        run_total = int(args.run_ops if args.run_ops is not None else 0)
    else:
        if args.ops is None:
            raise ValueError("Provide either (--load-ops and/or --run-ops) OR legacy --ops.")
        load_n = int(args.ops)
        run_total = int(args.ops)

    counts = split_counts(run_total, mix)
    run_inserts = int(counts.get("insert", 0))
    run_reads   = int(counts.get("read", 0))
    run_deletes = int(counts.get("delete", 0))

    if run_deletes > load_n:
        print(f"[WARN] DELETE needed from LOAD ({run_deletes}) > LOAD inserts ({load_n}); capping DELETE to {load_n}.")
        run_deletes = load_n

    if not args.negative and run_reads > load_n:
        print(f"[INFO] READ count ({run_reads}) > LOAD inserts ({load_n}); duplicate keys will be used for READ.")

    read_pool_need = 0 if args.negative else min(run_reads, load_n)
    need_from_load = min(read_pool_need + run_deletes, load_n)
    read_pool_size = need_from_load - run_deletes

    safe_scale = str(args.scale).replace(".", "_")
    tag = f"Synthetic_Skew_{safe_scale}_W{insert_pct}_R{read_pct}_D{delete_pct}_{fmt_ops(load_n)}_{fmt_ops(run_total)}"
    
    if args.negative:
      tag += "_NEG"

    load_path = Path(f"{tag}.load")
    run_path = Path(f"{tag}.run")
    keys_path = Path(f"{tag}.keys")  

    print("\n# Generating LOAD keys (vectorized batches)...")
    load_mark = 0
    produced = 0
    remaining_total = load_n
    remaining_pick = need_from_load
    picked_from_load: list[int] = []

    with load_path.open("w", buffering=1024 * 1024, encoding="utf-8") as lf, \
         keys_path.open("w", buffering=1024 * 1024, encoding="utf-8") as kf:
        while produced < load_n:
            bsz = min(args.batch, load_n - produced)
            keys = gen_keys_batch(probs, dom_bits, bsz, rng)

            # write LOAD lines
            lf.write("\n".join(f"INSERT {int(k)} 8" for k in keys) + "\n")
            # also store to temp .keys (optional / for debugging)
            kf.write("\n".join(str(int(k)) for k in keys) + "\n")

            if remaining_pick > 0:
                if remaining_total == bsz:
                    idx = rng.choice(bsz, remaining_pick, replace=False)
                    idx.sort()
                else:
                  take_prob = remaining_pick / max(1, remaining_total)
                  take_mask = rng.random(bsz) < take_prob
                  idx = np.nonzero(take_mask)[0]
                if idx.size > remaining_pick:
                    idx = idx[:remaining_pick]
                if idx.size > 0:
                    selected = keys[idx].astype(np.uint64)
                    picked_from_load.extend(int(k) for k in selected.tolist())
                    remaining_pick -= idx.size

            produced += bsz
            remaining_total -= bsz
            load_mark = progress_tick("LOAD", produced, load_n, load_mark)

    neg_read_keys = None
    if args.negative and run_reads > 0:
        print("\n# Building negative READ keys (seed-shifted stream; no set/sort)...")
        if args.seed is None:
            neg_rng = np.random.default_rng()       
        else:
            neg_rng = np.random.default_rng(args.seed + 1)
        neg_read_keys = gen_keys_batch(probs, dom_bits, run_reads, neg_rng)

    run_total_check = run_reads + run_inserts + run_deletes
    print(run_total_check)
    if run_total_check > 0:
        print("\n# Generating RUN ops...")
        run_mark = 0
        done = 0
        with run_path.open("w", buffering=1024 * 1024, encoding="utf-8") as rf:
            # READ
            if run_reads > 0:
                if args.negative:
                    for k in neg_read_keys:
                        rf.write(f"READ {int(k)}\n")
                        done += 1
                        run_mark = progress_tick("RUN ", done, run_total_check, run_mark)
                else:
                    read_pool = picked_from_load[:read_pool_size]
                    if read_pool:
                        pool_arr = np.array(read_pool, dtype=np.uint64)
                        use_replacement = run_reads > read_pool_size
                        to_write = run_reads
                        read_idx = 0
                        while to_write > 0:
                            bsz = min(args.batch, to_write)
                            if use_replacement:
                                idx = rng.integers(0, len(pool_arr), bsz)
                                batch_keys = pool_arr[idx]
                            else:
                                batch_keys = pool_arr[read_idx:read_idx + bsz]
                                read_idx += bsz
                            rf.write("\n".join(f"READ {int(k)}" for k in batch_keys) + "\n")
                            done += bsz
                            to_write -= bsz
                            run_mark = progress_tick("RUN ", done, run_total_check, run_mark)

            if run_deletes > 0:
                deletes_part = picked_from_load[read_pool_size:read_pool_size + run_deletes]
                for k in deletes_part:
                    rf.write(f"DELETE {int(k)}\n")
                    done += 1
                    run_mark = progress_tick("RUN ", done, run_total_check, run_mark)

            to_make = run_inserts
            while to_make > 0:
                bsz = min(args.batch, to_make)
                keys = gen_keys_batch(probs, dom_bits, bsz, rng)
                rf.write("\n".join(f"INSERT {int(k)} 8" for k in keys) + "\n")
                done += bsz
                to_make -= bsz
                run_mark = progress_tick("RUN ", done, run_total_check, run_mark)

    # cleanup (optional)
    if not args.keep_keys:
        try:
            keys_path.unlink()
        except OSError:
            pass

    if run_total_check > 0:
        subprocess.run(["shuf", "-o", str(run_path), str(run_path)], check=True)
        print(f"\nWrote:\n  {load_path.resolve()}\n  {run_path.resolve()}")
    else:
        subprocess.run(["shuf", "-o", str(load_path), str(load_path)], check=True)
        print(f"\nWrote:\n  {load_path.resolve()}")

if __name__ == "__main__":
    main()

