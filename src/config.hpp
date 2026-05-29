#ifndef RSOH_CONFIG_HPP
#define RSOH_CONFIG_HPP

#include <cmath>

/* Basic Parameters */
inline constexpr int kMaxLevel = 4;
inline constexpr int kDirectorySize = 256;
inline constexpr size_t kMaxSegmentSize = std::pow(kDirectorySize, kMaxLevel);
inline constexpr size_t kNumThreshold = 8;
inline constexpr size_t kMaxCapacity = 0;

inline constexpr size_t kSegmentBits = 11;
inline constexpr size_t kMask = (1 << kSegmentBits) - 1;
inline constexpr size_t kShift = kSegmentBits;

/* Parameters related to bucket configuration */
inline constexpr size_t kMaxBucketBit = 11;

/* Tuning Parameters */
#ifdef ONLY_LF
inline constexpr size_t kDefaultBucketBit = kMaxBucketBit;
#else
inline constexpr size_t kDefaultBucketBit = 9;
#endif
#ifdef PERF
inline constexpr float kTargetLF = 0.3;
#elif defined(MEM)
inline constexpr float kTargetLF = 0.7;
#else
inline constexpr float kTargetLF = 0.52;
#endif
inline constexpr size_t kDefaultEntryNum = pow(2, kDefaultBucketBit);
inline constexpr size_t kMinBucketBit = 4;
inline constexpr size_t kMinEntryNum = pow(2, kMinBucketBit);
inline constexpr size_t kNumPairPerBucket = 4;
inline constexpr int kNumCacheLine = 4;

/* Lookup table for reverse bits quickly */
#define R2(n) n, n + 2 * 64, n + 1 * 64, n + 3 * 64
#define R4(n) R2(n), R2(n + 2 * 16), R2(n + 1 * 16), R2(n + 3 * 16)
#define R6(n) R4(n), R4(n + 2 * 4), R4(n + 1 * 4), R4(n + 3 * 4)
static size_t reverse8bits_[256] = {R6(0), R6(2), R6(1), R6(3)};


/* For Calculate Load Factor (Utilization) */
inline static size_t nodeCnt = 0;
#endif // RSOH_CONFIG_HPP
