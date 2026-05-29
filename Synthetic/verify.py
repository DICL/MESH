#!/usr/bin/env python3
import argparse
import sys
import math
import numpy as np

def iter_load_keys(load_path):
    """Stream keys from a .load file: lines like 'INSERT <long> 8' (ignore comments)."""
    with open(load_path, "r", encoding="utf-8") as f:
        for line in f:
            if not line or line[0] == "#":
                continue
            parts = line.strip().split()
            if len(parts) < 2:
                continue
            # Format could be "INSERT <long> 8" or "INSERT|<long>|8" 등 변형도 허용하려면 아래 보정
            if parts[0].upper().startswith("INSERT"):
                try:
                    # "INSERT 123 8" 형태
                    key = int(parts[1])
                except ValueError:
                    # "INSERT|123|8" 같은 형태 대비
                    segs = line.replace("|", " ").split()
                    if len(segs) >= 2 and segs[0].upper().startswith("INSERT"):
                        key = int(segs[1])
                    else:
                        continue
                yield key

def bit_counts_from_load(load_path, limit=None):
    """Count 1s per bit (0..63, LSB=bit0) from .load file. limit=N to sample only first N keys."""
    ones = np.zeros(64, dtype=np.int64)
    total = 0
    for total, key in enumerate(iter_load_keys(load_path), start=1):
        # bit-pop streaming (no Python loops per bit)
        # approach: view into numpy? simple fast loop over 64 is fine in python? We'll do vectorized mask:
        k = key
        # small unrolled loop for 64 bits
        i = 0
        while k:
            # extract lowest set bit
            lsb = k & -k
            idx = (lsb.bit_length() - 1)
            ones[idx] += 1
            k ^= lsb
        # bits that are 0 remain
        if limit is not None and total >= limit:
            break
    return ones, total

def gaussian_theory_probs(n_peaks, scale):
    """Compute theoretical dominant probability per bit [0..63] = 0.5 + 0.5*exp(-0.5*((x-center)/scale)^2)."""
    probs = np.zeros(64, dtype=np.float64)
    region_size = 64 // n_peaks
    for d in range(n_peaks):
        start = d * region_size
        end = 64 if d == n_peaks - 1 else (d + 1) * region_size
        center = (start + end - 1) / 2.0
        xs = np.arange(start, end, dtype=np.float64)
        pdf_norm = np.exp(-0.5 * ((xs - center) / scale) ** 2)  # peak=1 at center
        probs[start:end] = 0.5 + 0.5 * pdf_norm
    return probs

def infer_dominant_by_region(bit_one_frac, n_peaks):
    """
    Infer dominant value (0/1) per region using the median of the two center bits.
    For each region, look at its two center bits' 1-fractions; if their avg >= 0.5, dominant=1 else 0.
    """
    region_size = 64 // n_peaks
    dom = np.zeros(n_peaks, dtype=np.uint8)
    for d in range(n_peaks):
        start = d * region_size
        end = 64 if d == n_peaks - 1 else (d + 1) * region_size
        center_left = int(math.floor((start + end - 1) / 2.0))
        center_right = int(math.ceil((start + end - 1) / 2.0))
        center_avg = 0.5 * (bit_one_frac[center_left] + bit_one_frac[center_right])
        dom[d] = 1 if center_avg >= 0.5 else 0
    return dom

def dominant_fraction_curve(bit_one_frac, dom_regions, n_peaks):
    """
    Convert per-bit 1-fractions into 'dominant fractions':
      if dominant in region is 1 -> use bit_one_frac,
      if dominant is 0         -> use (1 - bit_one_frac)
    """
    region_size = 64 // n_peaks
    dom_frac = np.empty(64, dtype=np.float64)
    for d in range(n_peaks):
        start = d * region_size
        end = 64 if d == n_peaks - 1 else (d + 1) * region_size
        if dom_regions[d] == 1:
            dom_frac[start:end] = bit_one_frac[start:end]
        else:
            dom_frac[start:end] = 1.0 - bit_one_frac[start:end]
    return dom_frac

def summarize_per_peak(dom_frac, theory=None, n_peaks=1):
    """Print compact per-peak lines; optionally compare with theory (corr/MAE)."""
    region_size = 64 // n_peaks
    for d in range(n_peaks):
        start = d * region_size
        end = 64 if d == n_peaks - 1 else (d + 1) * region_size
        vals = dom_frac[start:end]
        line = " ".join(f"{v:.4f}" for v in vals)
        print(f"Peak {d+1}: {line}")
        if theory is not None:
            t = theory[start:end]
            corr = np.corrcoef(vals, t)[0,1] if vals.size > 1 else float("nan")
            mae  = float(np.mean(np.abs(vals - t)))
            print(f"         (corr={corr:.4f}, MAE={mae:.4f})")

def main():
    ap = argparse.ArgumentParser(description="Verify multi-peak Gaussian bit distribution from a .load file.")
    ap.add_argument("--load", required=True, help="Path to .load file (INSERT <long> 8 per line).")
    ap.add_argument("--peaks", "-p", type=int, required=True, help="Number of peaks/regions (e.g., 2,4,8).")
    ap.add_argument("--limit", type=int, default=None, help="Optional: only read first N keys for quick check.")
    ap.add_argument("--scale", "-s", type=float, default=None, help="If given, compute theory curve for comparison.")
    args = ap.parse_args()

    ones, total = bit_counts_from_load(args.load, limit=args.limit)
    if total == 0:
        print("No keys read from the .load file.", file=sys.stderr)
        sys.exit(1)

    bit_one_frac = ones.astype(np.float64) / float(total)  # per bit P(bit==1)
    dom_regions = infer_dominant_by_region(bit_one_frac, args.peaks)
    dom_frac = dominant_fraction_curve(bit_one_frac, dom_regions, args.peaks)

    print(f"# Read {total:,} keys from {args.load}")
    print(f"# Inferred dominant per region: {dom_regions.tolist()}")
    print("# Dominant fraction per bit (should be high near each center, ~0.5 at edges):")
    theory = None
    if args.scale is not None:
        theory = gaussian_theory_probs(args.peaks, args.scale)
    summarize_per_peak(dom_frac, theory=theory, n_peaks=args.peaks)

    # Quick additional stats per peak
    region_size = 64 // args.peaks
    for d in range(args.peaks):
        start = d * region_size
        end = 64 if d == args.peaks - 1 else (d + 1) * region_size
        local = dom_frac[start:end]
        center_l = int(math.floor((start + end - 1) / 2.0))
        center_r = int(math.ceil((start + end - 1) / 2.0))
        print(f"Peak {d+1} summary: min={local.min():.3f}  mean={local.mean():.3f}  max={local.max():.3f}  centers=({center_l},{center_r}) -> ({dom_frac[center_l]:.3f},{dom_frac[center_r]:.3f})")

if __name__ == "__main__":
    main()


