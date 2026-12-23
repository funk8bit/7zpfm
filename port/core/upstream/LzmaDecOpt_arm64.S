// Upstream's ARM64 LZMA decoder (Asm/arm64/LzmaDecOpt.S), unchanged. A
// multi-architecture Apple build assembles each source for every slice;
// the other slices assemble nothing here. zpf_slice_definition builds
// LzmaDec.c for this external decoder in the arm64 slice.
#if defined(__aarch64__) || defined(__arm64__)
#include "../../../vendor/7zip/Asm/arm64/LzmaDecOpt.S"
#endif
