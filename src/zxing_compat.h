// ---- zxing_compat.h ----
#pragma once

#if __has_include(<ZXing/ReadBarcodes.h>)
  #include <ZXing/ReadBarcodes.h>
  #define ZXING_HAS_MULTI 1
#elif __has_include("ZXing/ReadBarcodes.h")
  #include "ZXing/ReadBarcodes.h"
  #define ZXING_HAS_MULTI 1
#elif __has_include(<ZXing/ReadBarcode.h>)
  #include <ZXing/ReadBarcode.h>
#elif __has_include("ZXing/ReadBarcode.h")
  #include "ReadBarcode.h"
#else
  #error "Cannot find ZXing ReadBarcode(s) header. Check include dirs."
#endif

#include <ZXing/ImageView.h>
#include <ZXing/DecodeHints.h>
#include <ZXing/Result.h>

// Uniform helper that returns a vector in both cases
inline std::vector<ZXing::Result>
ZXING_ReadAll(const ZXing::ImageView& iv, const ZXing::DecodeHints& hints) {
#ifdef ZXING_HAS_MULTI
    return ZXing::ReadBarcodes(iv, hints);     // multi-result API
#else
    std::vector<ZXing::Result> out;
    auto r = ZXing::ReadBarcode(iv, hints);    // single-result API
    if (r.isValid()) out.push_back(std::move(r));
    return out;
#endif
}
