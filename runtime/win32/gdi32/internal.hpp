/* Operations shared between GDI32 source files (not exported to the guest). */
#pragma once
#include "gdi32.hpp"

namespace Gdi32 {

uint8_t ResolveToNearestIndex(uint32_t color, uint32_t paletteAddr);
void TransformLPtoDP(const GdiContext& ctx, int32_t& x, int32_t& y);
void TransformDPtoLP(const GdiContext& ctx, int32_t& x, int32_t& y);
bool HasCustom32Masks(const GdiBitmap& bmp);
uint32_t Rop3Bits(uint32_t rop, uint32_t p, uint32_t s, uint32_t d);
uint16_t Encode16(uint8_t r, uint8_t g, uint8_t b, const GdiBitmap& bmp);
uint32_t Encode32(uint8_t r, uint8_t g, uint8_t b, const GdiBitmap& bmp);
uint32_t Encode32Ref(uint32_t ref, const GdiBitmap& bmp);
void Decode16(uint16_t c16, const GdiBitmap& bmp, uint8_t& r, uint8_t& g, uint8_t& b);
void Decode32(uint32_t c32, const GdiBitmap& bmp, uint8_t& r, uint8_t& g, uint8_t& b);
bool DecodeRLE(const uint8_t* src, uint32_t sizeImg, int width, int numRows, uint32_t compr, std::vector<uint8_t>& outIdx, std::vector<uint8_t>& outValid);
void MarkPrimarySurfaceDirty();
void AccumulateDCBounds(GdiContext& ctx, int left, int top, int right, int bottom);
void ApplyTransform(int windowOrgX, int windowOrgY, int viewportOrgX, int viewportOrgY, int& x, int& y);
bool DibFgIndex(uint32_t hbmp, uint32_t hdc, uint32_t colorRef, uint32_t& idx);
uint32_t DibBgIndex(uint32_t hbmp, uint32_t hdc, uint32_t fgColorRef, uint32_t fgIdx, uint32_t fallback);
bool ResolvePaletteIndexToRgb(uint8_t idx, uint32_t paletteAddr, uint8_t& r, uint8_t& g, uint8_t& b);
bool IsDIBFormatSupported(uint16_t bpp, uint32_t compr);
bool BitBltPointVisible(const GdiContext& ctx, int x, int y);
void AdjustIsotropicViewportExt(GdiContext& ctx);
void PutIndexedPixel(uint8_t* row, int x, int bpp, uint32_t idx);
void Put32(uint8_t* p, uint8_t r, uint8_t g, uint8_t b, uint8_t top, const GdiBitmap& bmp);
uint32_t IndexedBlitIndex(const GdiBitmap& dst, uint8_t r, uint8_t g, uint8_t b, bool quantize);
uint32_t GetIndexedPixel(const uint8_t* row, int x, int bpp);
void BlitToWindowClipped(const GdiContext& ctx, const uint8_t* rgba, int x, int y, int w, int h);
bool Same16Format(const GdiBitmap& a, const GdiBitmap& b);
bool Same32Masks(const GdiBitmap& a, const GdiBitmap& b);
bool SameIndexedFormat(const GdiBitmap& a, const GdiBitmap& b);
bool GetDCBoundsTargetSize(const GdiContext& ctx, int& outW, int& outH);
void GetDCDisplayMetrics(int& horzRes, int& vertRes, int& horzSize, int& vertSize);
bool DitherMonoWhite(uint8_t r, uint8_t g, uint8_t b, int x, int y);
uint32_t DitherMonoIndex(const GdiBitmap& dst, uint8_t r, uint8_t g, uint8_t b, int x, int y);
bool ResolveDibPalColor(uint16_t palIdx, uint32_t hPalette, uint8_t& r, uint8_t& g, uint8_t& b);
uint32_t Rop2AsPatRop3(int rop2);
uint32_t BlitPatternColor(uint32_t dcHandle, const GdiContext& ctx);

// FallbackText.cpp
void DrawFallbackText(const GdiContext& ctx, int x, int y, int wrapWidth, const std::string& text, uint32_t color);

} // namespace Gdi32
