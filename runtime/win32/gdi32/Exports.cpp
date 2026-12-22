// gdi32.dll exports: registration list (win32host_impl/reg/Register_gdi32.inc),
// in its order. Each entry's argument count is checked against the typed function.
// Not exported: the OpenGL pixel-format functions and SwapBuffers (no OpenGL layer).
#include "gdi32.hpp"
#include "internal.hpp"
#include "../api.hpp"

extern "C" {
#include "../win32.h"
}

using namespace Gdi32;

// n is the registered argument count: the bytes popped on return (stdcall).
#define GDI(name, fn, n) { "gdi32.dll", name, n, &api::Thunk<&fn>::invoke }

extern "C" const ApiDef gdi32_apis[] = {
    GDI("GetLayout", GetLayout, 1),
    GDI("SetLayout", SetLayout, 2),
    GDI("SetDIBitsToDevice", SetDIBitsToDevice, 12),
    GDI("SetPixel", SetPixel, 4),
    GDI("GetPixel", GetPixel, 3),
    GDI("GetDCOrgEx", GetDCOrgEx, 2),
    GDI("GdiSetBatchLimit", GdiSetBatchLimit, 1),
    GDI("GdiFlush", GdiFlush, 0),
    GDI("CreateFontIndirectW", CreateFontIndirectW, 1),
    GDI("GetObjectW", GetObjectW, 3),
    GDI("GetTextFaceW", GetTextFaceW, 3),
    GDI("EnumFontsW", EnumFontsW, 4),
    GDI("GetTextMetricsW", GetTextMetricsW, 2),
    GDI("GetTextExtentPoint32W", GetTextExtentPoint32W, 4),
    GDI("TextOutW", TextOutW, 5),
    GDI("EnumFontFamiliesW", EnumFontFamiliesW, 4),
    GDI("EnumFontFamiliesExA", EnumFontFamiliesExA, 5),
    GDI("CopyMetaFileW", CopyMetaFileW, 2),
    GDI("CreateMetaFileA", CreateMetaFileA, 1),
    GDI("CopyMetaFileA", CopyMetaFileA, 2),
    GDI("CloseMetaFile", CloseMetaFile, 1),
    GDI("DeleteMetaFile", DeleteMetaFile, 1),
    GDI("SetMapMode", SetMapMode, 2),
    GDI("PlayMetaFileRecord", PlayMetaFileRecord, 4),
    GDI("SelectClipRgn", SelectClipRgn, 2),
    GDI("OffsetWindowOrgEx", OffsetWindowOrgEx, 4),
    GDI("SetTextCharacterExtra", SetTextCharacterExtra, 2),
    GDI("SetPolyFillMode", SetPolyFillMode, 2),
    GDI("SelectClipPath", SelectClipPath, 2),
    GDI("CreateDCW", CreateDCW, 4),
    GDI("CreatePatternBrush", CreatePatternBrush, 1),
    GDI("ExcludeClipRect", ExcludeClipRect, 5),
    GDI("IntersectClipRect", IntersectClipRect, 5),
    GDI("ScaleViewportExtEx", ScaleViewportExtEx, 6),
    GDI("ScaleWindowExtEx", ScaleWindowExtEx, 6),
    GDI("GetStretchBltMode", GetStretchBltMode, 1),
    GDI("SetROP2", SetROP2, 2),
    GDI("CreateFontW", CreateFontW, 14),
    GDI("GetClipBox", GetClipBox, 2),
    GDI("TextOutA", TextOutA, 5),
    GDI("Rectangle", Rectangle, 5),
    GDI("CreateSolidBrush", CreateSolidBrush, 1),
    GDI("CreateBrushIndirect", CreateBrushIndirect, 1),
    GDI("SelectObject", SelectObject, 2),
    GDI("DeleteObject", DeleteObject, 1),
    GDI("GetStockObject", GetStockObject, 1),
    GDI("BeginPath", BeginPath, 1),
    GDI("EndPath", EndPath, 1),
    GDI("AbortPath", AbortPath, 1),
    GDI("CloseFigure", CloseFigure, 1),
    GDI("StrokePath", StrokePath, 1),
    GDI("FillPath", FillPath, 1),
    GDI("StrokeAndFillPath", StrokeAndFillPath, 1),
    GDI("FlattenPath", FlattenPath, 1),
    GDI("WidenPath", WidenPath, 1),
    GDI("GetPath", GetPath, 4),
    GDI("PathToRegion", PathToRegion, 1),
    GDI("EnumFontFamiliesA", EnumFontFamiliesA, 4),
    GDI("ResetDCA", ResetDCA, 2),
    GDI("CreateCompatibleDC", CreateCompatibleDC, 1),
    GDI("DeleteDC", DeleteDC, 1),
    GDI("SaveDC", SaveDC, 1),
    GDI("RestoreDC", RestoreDC, 2),
    GDI("BitBlt", BitBlt, 9),
    GDI("StretchBlt", StretchBlt, 11),
    GDI("GetDeviceCaps", GetDeviceCaps, 2),
    GDI("SetBkMode", SetBkMode, 2),
    GDI("SetTextColor", SetTextColor, 2),
    GDI("SetTextAlign", SetTextAlign, 2),
    GDI("StretchDIBits", StretchDIBits, 13),
    GDI("GetDIBits", GetDIBits, 7),
    GDI("GetNearestPaletteIndex", GetNearestPaletteIndex, 2),
    GDI("CreateCompatibleBitmap", CreateCompatibleBitmap, 3),
    GDI("CreateDIBitmap", CreateDIBitmap, 6),
    GDI("CreatePalette", CreatePalette, 1),
    GDI("SelectPalette", SelectPalette, 3),
    GDI("RealizePalette", RealizePalette, 1),
    GDI("SetPaletteEntries", SetPaletteEntries, 4),
    GDI("SetStretchBltMode", SetStretchBltMode, 2),
    GDI("GetObjectA", GetObjectA, 3),
    GDI("GetTextMetricsA", GetTextMetricsA, 2),
    GDI("CreateFontIndirectA", CreateFontIndirectA, 1),
    GDI("SetWindowOrgEx", SetWindowOrgEx, 4),
    GDI("SetViewportOrgEx", SetViewportOrgEx, 4),
    GDI("OffsetViewportOrgEx", OffsetViewportOrgEx, 4),
    GDI("DPtoLP", DPtoLP, 3),
    GDI("SetGraphicsMode", SetGraphicsMode, 2),
    GDI("ModifyWorldTransform", ModifyWorldTransform, 3),
    GDI("SetDIBColorTable", SetDIBColorTable, 4),
    GDI("CreateDCA", CreateDCA, 4),
    GDI("CreateICW", CreateICW, 4),
    GDI("CreateICA", CreateICA, 4),
    GDI("CreateDIBSection", CreateDIBSection, 6),
    GDI("CreatePen", CreatePen, 3),
    GDI("CreatePenIndirect", CreatePenIndirect, 1),
    GDI("LineTo", LineTo, 3),
    GDI("MoveToEx", MoveToEx, 4),
    GDI("CreateHatchBrush", CreateHatchBrush, 2),
    GDI("AddFontResourceA", AddFontResourceA, 1),
    GDI("RemoveFontResourceA", RemoveFontResourceA, 1),
    GDI("AddFontResourceW", AddFontResourceW, 1),
    GDI("AddFontResourceExA", AddFontResourceExA, 3),
    GDI("AddFontResourceExW", AddFontResourceExW, 3),
    GDI("RemoveFontResourceW", RemoveFontResourceW, 1),
    GDI("RemoveFontResourceExA", RemoveFontResourceExA, 3),
    GDI("RemoveFontResourceExW", RemoveFontResourceExW, 3),
    GDI("AddFontMemResourceEx", AddFontMemResourceEx, 4),
    GDI("RemoveFontMemResourceEx", RemoveFontMemResourceEx, 1),
    GDI("CreateScalableFontResourceA", CreateScalableFontResourceA, 4),
    GDI("CreateScalableFontResourceW", CreateScalableFontResourceW, 4),
    GDI("CreateHalftonePalette", CreateHalftonePalette, 1),
    GDI("CreateDIBPatternBrush", CreateDIBPatternBrush, 2),
    GDI("CreateDIBPatternBrushPt", CreateDIBPatternBrushPt, 2),
    GDI("SetBrushOrgEx", SetBrushOrgEx, 4),
    GDI("EndDoc", EndDoc, 1),
    GDI("EndPage", EndPage, 1),
    GDI("CreateRectRgnIndirect", CreateRectRgnIndirect, 1),
    GDI("StartPage", StartPage, 1),
    GDI("GetDIBColorTable", GetDIBColorTable, 4),
    GDI("SetAbortProc", SetAbortProc, 2),
    GDI("CreateFontA", CreateFontA, 14),
    GDI("StartDocA", StartDocA, 2),
    GDI("GetTextExtentPointA", GetTextExtentPointA, 4),
    GDI("GetTextExtentPointW", GetTextExtentPointW, 4),
    GDI("GetTextExtentPoint32A", GetTextExtentPoint32A, 4),
    GDI("AnimatePalette", AnimatePalette, 4),
    GDI("GetPaletteEntries", GetPaletteEntries, 4),
    GDI("GetWindowOrgEx", GetWindowOrgEx, 2),
    GDI("GetViewportOrgEx", GetViewportOrgEx, 2),
    GDI("GetCharWidthA", GetCharWidthA, 4),
    GDI("GetCharABCWidthsA", GetCharABCWidthsA, 4),
    GDI("GetCharABCWidthsW", GetCharABCWidthsW, 4),
    GDI("GetCharABCWidthsI", GetCharABCWidthsI, 5),
    GDI("GetCharWidthW", GetCharWidthW, 4),
    GDI("GetCharWidthI", GetCharWidthI, 5),
    GDI("GetCharacterPlacementW", GetCharacterPlacementW, 6),
    GDI("GetCharacterPlacementA", GetCharacterPlacementA, 6),
    GDI("GetFontLanguageInfo", GetFontLanguageInfo, 1),
    GDI("TranslateCharsetInfo", TranslateCharsetInfo, 3),
    GDI("GetGlyphOutlineW", GetGlyphOutlineW, 7),
    GDI("GetGlyphOutlineA", GetGlyphOutlineA, 7),
    GDI("GetOutlineTextMetricsA", GetOutlineTextMetricsA, 3),
    GDI("GetOutlineTextMetricsW", GetOutlineTextMetricsW, 3),
    GDI("GetGlyphIndicesA", GetGlyphIndicesA, 5),
    GDI("GetGlyphIndicesW", GetGlyphIndicesW, 5),
    GDI("GetTextCharset", GetTextCharset, 1),
    GDI("GetTextCharsetInfo", GetTextCharsetInfo, 3),
    GDI("GetCharWidth32A", GetCharWidth32A, 4),
    GDI("GetCharWidth32W", GetCharWidth32W, 4),
    GDI("GetFontData", GetFontData, 5),
    GDI("GetKerningPairsW", GetKerningPairsW, 3),
    GDI("GetKerningPairsA", GetKerningPairsA, 3),
    GDI("GetKerningPairs", GetKerningPairsA, 3),
    GDI("GetFontUnicodeRanges", GetFontUnicodeRanges, 2),
    GDI("GetTextExtentExPointW", GetTextExtentExPointW, 7),
    GDI("GetTextExtentExPointI", GetTextExtentExPointI, 7),
    GDI("GetTextExtentPointI", GetTextExtentPointI, 4),
    GDI("GetCharABCWidthsFloatA", GetCharABCWidthsFloatA, 4),
    GDI("GetCharABCWidthsFloatW", GetCharABCWidthsFloatW, 4),
    GDI("GetCharWidthFloatA", GetCharWidthFloatA, 4),
    GDI("GetCharWidthFloatW", GetCharWidthFloatW, 4),
    GDI("EnumFontFamiliesExW", EnumFontFamiliesExW, 5),
    GDI("EnumFontsA", EnumFontsA, 4),
    GDI("GetTextExtentExPointA", GetTextExtentExPointA, 7),
    GDI("GetTextFaceA", GetTextFaceA, 3),
    GDI("GetRasterizerCaps", GetRasterizerCaps, 2),
    GDI("GetBkColor", GetBkColor, 1),
    GDI("GetBkMode", GetBkMode, 1),
    GDI("GetTextAlign", GetTextAlign, 1),
    GDI("GetPolyFillMode", GetPolyFillMode, 1),
    GDI("CreateRectRgn", CreateRectRgn, 4),
    GDI("CreatePolygonRgn", CreatePolygonRgn, 3),
    GDI("FloodFill", FloodFill, 4),
    GDI("CreateEllipticRgn", CreateEllipticRgn, 4),
    GDI("CreateRoundRectRgn", CreateRoundRectRgn, 6),
    GDI("SetRectRgn", SetRectRgn, 5),
    GDI("CombineRgn", CombineRgn, 4),
    GDI("LPtoDP", LPtoDP, 3),
    GDI("GetCurrentPositionEx", GetCurrentPositionEx, 2),
    GDI("GetViewportExtEx", GetViewportExtEx, 2),
    GDI("SetViewportExtEx", SetViewportExtEx, 4),
    GDI("GetWindowExtEx", GetWindowExtEx, 2),
    GDI("SetWindowExtEx", SetWindowExtEx, 4),
    GDI("PtVisible", PtVisible, 3),
    GDI("RectVisible", RectVisible, 2),
    GDI("ExtTextOutA", ExtTextOutA, 8),
    GDI("Escape", Escape, 5),
    GDI("AbortDoc", AbortDoc, 1),
    GDI("GetNearestColor", GetNearestColor, 2),
    GDI("GetSystemPaletteUse", GetSystemPaletteUse, 1),
    GDI("SetSystemPaletteUse", SetSystemPaletteUse, 2),
    GDI("SetBkColor", SetBkColor, 2),
    GDI("GetSystemPaletteEntries", GetSystemPaletteEntries, 4),
    GDI("UnrealizeObject", UnrealizeObject, 1),
    GDI("PatBlt", PatBlt, 6),
    GDI("GetMapMode", GetMapMode, 1),
    GDI("GetCurrentObject", GetCurrentObject, 2),
    GDI("OffsetClipRgn", OffsetClipRgn, 3),
    GDI("SetTextJustification", SetTextJustification, 3),
    GDI("ArcTo", ArcTo, 9),
    GDI("SetArcDirection", SetArcDirection, 2),
    GDI("SetMapperFlags", SetMapperFlags, 2),
    GDI("PolylineTo", PolylineTo, 3),
    GDI("SetColorAdjustment", SetColorAdjustment, 2),
    GDI("PolyDraw", PolyDraw, 4),
    GDI("GetClipRgn", GetClipRgn, 2),
    GDI("PolyBezierTo", PolyBezierTo, 3),
    GDI("ExtSelectClipRgn", ExtSelectClipRgn, 3),
    GDI("GetObjectType", GetObjectType, 1),
    GDI("EnumMetaFile", EnumMetaFile, 4),
    GDI("PlayMetaFile", PlayMetaFile, 2),
    GDI("ExtCreatePen", ExtCreatePen, 5),
    GDI("GetTextColor", GetTextColor, 1),
    GDI("GetROP2", GetROP2, 1),
    GDI("CreateBitmap", CreateBitmap, 5),
    GDI("CreateBitmapIndirect", CreateBitmapIndirect, 1),
    GDI("GetBitmapBits", GetBitmapBits, 3),
    GDI("SetBitmapBits", SetBitmapBits, 3),
    GDI("D3DKMTCloseAdapter", D3DKMTCloseAdapter, 1),
    GDI("D3DKMTCreateDCFromMemory", D3DKMTCreateDCFromMemory, 1),
    GDI("D3DKMTCreateDevice", D3DKMTCreateDevice, 1),
    GDI("D3DKMTCreateKeyedMutex2", D3DKMTCreateKeyedMutex2, 1),
    GDI("D3DKMTDestroyAllocation", D3DKMTDestroyAllocation, 1),
    GDI("D3DKMTDestroyDCFromMemory", D3DKMTDestroyDCFromMemory, 1),
    GDI("D3DKMTDestroyDevice", D3DKMTDestroyDevice, 1),
    GDI("D3DKMTDestroyKeyedMutex", D3DKMTDestroyKeyedMutex, 1),
    GDI("D3DKMTDestroySynchronizationObject", D3DKMTDestroySynchronizationObject, 1),
    GDI("D3DKMTEscape", D3DKMTEscape, 1),
    GDI("D3DKMTOpenAdapterFromLuid", D3DKMTOpenAdapterFromLuid, 1),
    GDI("D3DKMTOpenResource2", D3DKMTOpenResource2, 1),
    GDI("D3DKMTOpenResourceFromNtHandle", D3DKMTOpenResourceFromNtHandle, 1),
    GDI("D3DKMTOpenSyncObjectFromNtHandle", D3DKMTOpenSyncObjectFromNtHandle, 1),
    GDI("D3DKMTOpenSynchronizationObject", D3DKMTOpenSynchronizationObject, 1),
    GDI("D3DKMTQueryResourceInfo", D3DKMTQueryResourceInfo, 1),
    GDI("GetICMProfileW", GetICMProfileW, 3),
    GDI("GetICMProfileA", GetICMProfileA, 3),
    GDI("SetICMMode", SetICMMode, 2),
    GDI("SetICMProfileA", SetICMProfileA, 2),
    GDI("SetICMProfileW", SetICMProfileW, 2),
    GDI("EnumICMProfilesA", EnumICMProfilesA, 3),
    GDI("EnumICMProfilesW", EnumICMProfilesW, 3),
    GDI("SetPixelV", SetPixelV, 4),
    GDI("PolyPolygon", PolyPolygon, 4),
    GDI("AngleArc", AngleArc, 6),
    GDI("DrawEscape", DrawEscape, 4),
    GDI("CreateDiscardableBitmap", CreateDiscardableBitmap, 3),
    GDI("SetDIBits", SetDIBits, 7),
    GDI("Polygon", Polygon, 3),
    GDI("Ellipse", Ellipse, 5),
    GDI("InvertRgn", InvertRgn, 2),
    GDI("RoundRect", RoundRect, 7),
    GDI("FillRgn", FillRgn, 3),
    GDI("ExtTextOutW", ExtTextOutW, 8),
    GDI("UpdateColors", UpdateColors, 1),
    GDI("GetDCPenColor", GetDCPenColor, 1),
    GDI("GetTextCharacterExtra", GetTextCharacterExtra, 1),
    GDI("GetDCBrushColor", GetDCBrushColor, 1),
    GDI("GetArcDirection", GetArcDirection, 1),
    GDI("OffsetRgn", OffsetRgn, 3),
    GDI("SetDCBrushColor", SetDCBrushColor, 2),
    GDI("GetBrushOrgEx", GetBrushOrgEx, 2),
    GDI("GetRandomRgn", GetRandomRgn, 3),
    GDI("SetDCPenColor", SetDCPenColor, 2),
    GDI("Arc", Arc, 9),
    GDI("Pie", Pie, 9),
    GDI("PolyTextOutA", PolyTextOutA, 3),
    GDI("SetWorldTransform", SetWorldTransform, 2),
    GDI("GetGraphicsMode", GetGraphicsMode, 1),
    GDI("SetMetaRgn", SetMetaRgn, 1),
    GDI("GetWorldTransform", GetWorldTransform, 2),
    GDI("GetMiterLimit", GetMiterLimit, 2),
    GDI("SetMiterLimit", SetMiterLimit, 3),
    GDI("GetBoundsRect", GetBoundsRect, 3),
    GDI("SetBoundsRect", SetBoundsRect, 3),
    GDI("GdiTransparentBlt", GdiTransparentBlt, 11),
    GDI("GdiAlphaBlend", GdiAlphaBlend, 11),
    GDI("GdiGradientFill", GdiGradientFill, 6),
    GDI("GetRegionData", GetRegionData, 3),
    GDI("ExtCreateRegion", ExtCreateRegion, 3),
    GDI("CreatePolyPolygonRgn", CreatePolyPolygonRgn, 4),
    GDI("ResizePalette", ResizePalette, 2),
    GDI("PaintRgn", PaintRgn, 2),
    GDI("PolyBezier", PolyBezier, 3),
    GDI("EqualRgn", EqualRgn, 2),
    GDI("GetRgnBox", GetRgnBox, 2),
    GDI("PtInRegion", PtInRegion, 3),
    GDI("RectInRegion", RectInRegion, 2),
    GDI("GetDeviceGammaRamp", GetDeviceGammaRamp, 2),
    GDI("SetDeviceGammaRamp", SetDeviceGammaRamp, 2),
    GDI("Chord", Chord, 9),
    GDI("PlgBlt", PlgBlt, 10),
    GDI("PolyPolyline", PolyPolyline, 4),
    GDI("FrameRgn", FrameRgn, 5),
    GDI("MaskBlt", MaskBlt, 12),
    GDI("Polyline", Polyline, 3),
    GDI("ExtFloodFill", ExtFloodFill, 5),
    GDI("PolyTextOutW", PolyTextOutW, 3),
    GDI("D3DKMTReleaseProcessVidPnSourceOwners", D3DKMTReleaseProcessVidPnSourceOwners, 1),
    GDI("D3DKMTWaitForVerticalBlankEvent", D3DKMTWaitForVerticalBlankEvent, 1),
    GDI("D3DKMTQueryAdapterInfo", D3DKMTQueryAdapterInfo, 1),
    GDI("D3DKMTOpenAdapterFromHdc", D3DKMTOpenAdapterFromHdc, 1),
    GDI("D3DKMTSetGammaRamp", D3DKMTSetGammaRamp, 1),
    GDI("GdiGetCharDimensions", GdiGetCharDimensions, 3),
    GDI("ExtEscape", ExtEscape, 6),
    GDI("CreateMetaFileW", CreateMetaFileW, 1),
    GDI("SetMetaFileBitsEx", SetMetaFileBitsEx, 2),
    GDI("GetMetaFileBitsEx", GetMetaFileBitsEx, 3),
    GDI("CopyEnhMetaFileW", CopyEnhMetaFileW, 2),
    GDI("DeleteEnhMetaFile", DeleteEnhMetaFile, 1),
    GDI("GetEnhMetaFileBits", GetEnhMetaFileBits, 3),
    GDI("GetEnhMetaFileHeader", GetEnhMetaFileHeader, 3),
    GDI("SetEnhMetaFileBits", SetEnhMetaFileBits, 2),
    GDI("PlayEnhMetaFile", PlayEnhMetaFile, 3),
    GDI("GetWinMetaFileBits", GetWinMetaFileBits, 5),
    GDI("SetWinMetaFileBits", SetWinMetaFileBits, 4),
    GDI("LineDDA", LineDDA, 6),
};
extern "C" const size_t gdi32_api_count = sizeof(gdi32_apis) / sizeof(gdi32_apis[0]);

static_assert(api::Thunk<&GetLayout>::nargs == 1, "GetLayout");
static_assert(api::Thunk<&SetLayout>::nargs == 2, "SetLayout");
static_assert(api::Thunk<&SetDIBitsToDevice>::nargs == 12, "SetDIBitsToDevice");
static_assert(api::Thunk<&SetPixel>::nargs == 4, "SetPixel");
static_assert(api::Thunk<&GetPixel>::nargs == 3, "GetPixel");
static_assert(api::Thunk<&GetDCOrgEx>::nargs == 2, "GetDCOrgEx");
static_assert(api::Thunk<&GdiSetBatchLimit>::nargs == 1, "GdiSetBatchLimit");
static_assert(api::Thunk<&GdiFlush>::nargs == 0, "GdiFlush");
static_assert(api::Thunk<&CreateFontIndirectW>::nargs == 1, "CreateFontIndirectW");
static_assert(api::Thunk<&GetObjectW>::nargs == 3, "GetObjectW");
static_assert(api::Thunk<&GetTextFaceW>::nargs == 3, "GetTextFaceW");
static_assert(api::Thunk<&EnumFontsW>::nargs == 4, "EnumFontsW");
static_assert(api::Thunk<&GetTextMetricsW>::nargs == 2, "GetTextMetricsW");
static_assert(api::Thunk<&GetTextExtentPoint32W>::nargs == 4, "GetTextExtentPoint32W");
static_assert(api::Thunk<&TextOutW>::nargs == 5, "TextOutW");
static_assert(api::Thunk<&EnumFontFamiliesW>::nargs == 4, "EnumFontFamiliesW");
static_assert(api::Thunk<&EnumFontFamiliesExA>::nargs == 5, "EnumFontFamiliesExA");
static_assert(api::Thunk<&CopyMetaFileW>::nargs == 2, "CopyMetaFileW");
static_assert(api::Thunk<&CreateMetaFileA>::nargs == 1, "CreateMetaFileA");
static_assert(api::Thunk<&CopyMetaFileA>::nargs == 2, "CopyMetaFileA");
static_assert(api::Thunk<&CloseMetaFile>::nargs == 1, "CloseMetaFile");
static_assert(api::Thunk<&DeleteMetaFile>::nargs == 1, "DeleteMetaFile");
static_assert(api::Thunk<&SetMapMode>::nargs == 2, "SetMapMode");
static_assert(api::Thunk<&PlayMetaFileRecord>::nargs == 4, "PlayMetaFileRecord");
static_assert(api::Thunk<&SelectClipRgn>::nargs == 2, "SelectClipRgn");
static_assert(api::Thunk<&OffsetWindowOrgEx>::nargs == 4, "OffsetWindowOrgEx");
static_assert(api::Thunk<&SetTextCharacterExtra>::nargs == 2, "SetTextCharacterExtra");
static_assert(api::Thunk<&SetPolyFillMode>::nargs == 2, "SetPolyFillMode");
static_assert(api::Thunk<&SelectClipPath>::nargs == 2, "SelectClipPath");
static_assert(api::Thunk<&CreateDCW>::nargs == 4, "CreateDCW");
static_assert(api::Thunk<&CreatePatternBrush>::nargs == 1, "CreatePatternBrush");
static_assert(api::Thunk<&ExcludeClipRect>::nargs == 5, "ExcludeClipRect");
static_assert(api::Thunk<&IntersectClipRect>::nargs == 5, "IntersectClipRect");
static_assert(api::Thunk<&ScaleViewportExtEx>::nargs == 6, "ScaleViewportExtEx");
static_assert(api::Thunk<&ScaleWindowExtEx>::nargs == 6, "ScaleWindowExtEx");
static_assert(api::Thunk<&GetStretchBltMode>::nargs == 1, "GetStretchBltMode");
static_assert(api::Thunk<&SetROP2>::nargs == 2, "SetROP2");
static_assert(api::Thunk<&CreateFontW>::nargs == 14, "CreateFontW");
static_assert(api::Thunk<&GetClipBox>::nargs == 2, "GetClipBox");
static_assert(api::Thunk<&TextOutA>::nargs == 5, "TextOutA");
static_assert(api::Thunk<&Rectangle>::nargs == 5, "Rectangle");
static_assert(api::Thunk<&CreateSolidBrush>::nargs == 1, "CreateSolidBrush");
static_assert(api::Thunk<&CreateBrushIndirect>::nargs == 1, "CreateBrushIndirect");
static_assert(api::Thunk<&SelectObject>::nargs == 2, "SelectObject");
static_assert(api::Thunk<&DeleteObject>::nargs == 1, "DeleteObject");
static_assert(api::Thunk<&GetStockObject>::nargs == 1, "GetStockObject");
static_assert(api::Thunk<&BeginPath>::nargs == 1, "BeginPath");
static_assert(api::Thunk<&EndPath>::nargs == 1, "EndPath");
static_assert(api::Thunk<&AbortPath>::nargs == 1, "AbortPath");
static_assert(api::Thunk<&CloseFigure>::nargs == 1, "CloseFigure");
static_assert(api::Thunk<&StrokePath>::nargs == 1, "StrokePath");
static_assert(api::Thunk<&FillPath>::nargs == 1, "FillPath");
static_assert(api::Thunk<&StrokeAndFillPath>::nargs == 1, "StrokeAndFillPath");
static_assert(api::Thunk<&FlattenPath>::nargs == 1, "FlattenPath");
static_assert(api::Thunk<&WidenPath>::nargs == 1, "WidenPath");
static_assert(api::Thunk<&GetPath>::nargs == 4, "GetPath");
static_assert(api::Thunk<&PathToRegion>::nargs == 1, "PathToRegion");
static_assert(api::Thunk<&EnumFontFamiliesA>::nargs == 4, "EnumFontFamiliesA");
static_assert(api::Thunk<&ResetDCA>::nargs == 2, "ResetDCA");
static_assert(api::Thunk<&CreateCompatibleDC>::nargs == 1, "CreateCompatibleDC");
static_assert(api::Thunk<&DeleteDC>::nargs == 1, "DeleteDC");
static_assert(api::Thunk<&SaveDC>::nargs == 1, "SaveDC");
static_assert(api::Thunk<&RestoreDC>::nargs == 2, "RestoreDC");
static_assert(api::Thunk<&BitBlt>::nargs == 9, "BitBlt");
static_assert(api::Thunk<&StretchBlt>::nargs == 11, "StretchBlt");
static_assert(api::Thunk<&GetDeviceCaps>::nargs == 2, "GetDeviceCaps");
static_assert(api::Thunk<&SetBkMode>::nargs == 2, "SetBkMode");
static_assert(api::Thunk<&SetTextColor>::nargs == 2, "SetTextColor");
static_assert(api::Thunk<&SetTextAlign>::nargs == 2, "SetTextAlign");
static_assert(api::Thunk<&StretchDIBits>::nargs == 13, "StretchDIBits");
static_assert(api::Thunk<&GetDIBits>::nargs == 7, "GetDIBits");
static_assert(api::Thunk<&GetNearestPaletteIndex>::nargs == 2, "GetNearestPaletteIndex");
static_assert(api::Thunk<&CreateCompatibleBitmap>::nargs == 3, "CreateCompatibleBitmap");
static_assert(api::Thunk<&CreateDIBitmap>::nargs == 6, "CreateDIBitmap");
static_assert(api::Thunk<&CreatePalette>::nargs == 1, "CreatePalette");
static_assert(api::Thunk<&SelectPalette>::nargs == 3, "SelectPalette");
static_assert(api::Thunk<&RealizePalette>::nargs == 1, "RealizePalette");
static_assert(api::Thunk<&SetPaletteEntries>::nargs == 4, "SetPaletteEntries");
static_assert(api::Thunk<&SetStretchBltMode>::nargs == 2, "SetStretchBltMode");
static_assert(api::Thunk<&GetObjectA>::nargs == 3, "GetObjectA");
static_assert(api::Thunk<&GetTextMetricsA>::nargs == 2, "GetTextMetricsA");
static_assert(api::Thunk<&CreateFontIndirectA>::nargs == 1, "CreateFontIndirectA");
static_assert(api::Thunk<&SetWindowOrgEx>::nargs == 4, "SetWindowOrgEx");
static_assert(api::Thunk<&SetViewportOrgEx>::nargs == 4, "SetViewportOrgEx");
static_assert(api::Thunk<&OffsetViewportOrgEx>::nargs == 4, "OffsetViewportOrgEx");
static_assert(api::Thunk<&DPtoLP>::nargs == 3, "DPtoLP");
static_assert(api::Thunk<&SetGraphicsMode>::nargs == 2, "SetGraphicsMode");
static_assert(api::Thunk<&ModifyWorldTransform>::nargs == 3, "ModifyWorldTransform");
static_assert(api::Thunk<&SetDIBColorTable>::nargs == 4, "SetDIBColorTable");
static_assert(api::Thunk<&CreateDCA>::nargs == 4, "CreateDCA");
static_assert(api::Thunk<&CreateICW>::nargs == 4, "CreateICW");
static_assert(api::Thunk<&CreateICA>::nargs == 4, "CreateICA");
static_assert(api::Thunk<&CreateDIBSection>::nargs == 6, "CreateDIBSection");
static_assert(api::Thunk<&CreatePen>::nargs == 3, "CreatePen");
static_assert(api::Thunk<&CreatePenIndirect>::nargs == 1, "CreatePenIndirect");
static_assert(api::Thunk<&LineTo>::nargs == 3, "LineTo");
static_assert(api::Thunk<&MoveToEx>::nargs == 4, "MoveToEx");
static_assert(api::Thunk<&CreateHatchBrush>::nargs == 2, "CreateHatchBrush");
static_assert(api::Thunk<&AddFontResourceA>::nargs == 1, "AddFontResourceA");
static_assert(api::Thunk<&RemoveFontResourceA>::nargs == 1, "RemoveFontResourceA");
static_assert(api::Thunk<&AddFontResourceW>::nargs == 1, "AddFontResourceW");
static_assert(api::Thunk<&AddFontResourceExA>::nargs == 3, "AddFontResourceExA");
static_assert(api::Thunk<&AddFontResourceExW>::nargs == 3, "AddFontResourceExW");
static_assert(api::Thunk<&RemoveFontResourceW>::nargs == 1, "RemoveFontResourceW");
static_assert(api::Thunk<&RemoveFontResourceExA>::nargs == 3, "RemoveFontResourceExA");
static_assert(api::Thunk<&RemoveFontResourceExW>::nargs == 3, "RemoveFontResourceExW");
static_assert(api::Thunk<&AddFontMemResourceEx>::nargs == 4, "AddFontMemResourceEx");
static_assert(api::Thunk<&RemoveFontMemResourceEx>::nargs == 1, "RemoveFontMemResourceEx");
static_assert(api::Thunk<&CreateScalableFontResourceA>::nargs == 4, "CreateScalableFontResourceA");
static_assert(api::Thunk<&CreateScalableFontResourceW>::nargs == 4, "CreateScalableFontResourceW");
static_assert(api::Thunk<&CreateHalftonePalette>::nargs == 1, "CreateHalftonePalette");
static_assert(api::Thunk<&CreateDIBPatternBrush>::nargs == 2, "CreateDIBPatternBrush");
static_assert(api::Thunk<&CreateDIBPatternBrushPt>::nargs == 2, "CreateDIBPatternBrushPt");
static_assert(api::Thunk<&SetBrushOrgEx>::nargs == 4, "SetBrushOrgEx");
static_assert(api::Thunk<&EndDoc>::nargs == 1, "EndDoc");
static_assert(api::Thunk<&EndPage>::nargs == 1, "EndPage");
static_assert(api::Thunk<&CreateRectRgnIndirect>::nargs == 1, "CreateRectRgnIndirect");
static_assert(api::Thunk<&StartPage>::nargs == 1, "StartPage");
static_assert(api::Thunk<&GetDIBColorTable>::nargs == 4, "GetDIBColorTable");
static_assert(api::Thunk<&SetAbortProc>::nargs == 2, "SetAbortProc");
static_assert(api::Thunk<&CreateFontA>::nargs == 14, "CreateFontA");
static_assert(api::Thunk<&StartDocA>::nargs == 2, "StartDocA");
static_assert(api::Thunk<&GetTextExtentPointA>::nargs == 4, "GetTextExtentPointA");
static_assert(api::Thunk<&GetTextExtentPointW>::nargs == 4, "GetTextExtentPointW");
static_assert(api::Thunk<&GetTextExtentPoint32A>::nargs == 4, "GetTextExtentPoint32A");
static_assert(api::Thunk<&AnimatePalette>::nargs == 4, "AnimatePalette");
static_assert(api::Thunk<&GetPaletteEntries>::nargs == 4, "GetPaletteEntries");
static_assert(api::Thunk<&GetWindowOrgEx>::nargs == 2, "GetWindowOrgEx");
static_assert(api::Thunk<&GetViewportOrgEx>::nargs == 2, "GetViewportOrgEx");
static_assert(api::Thunk<&GetCharWidthA>::nargs == 4, "GetCharWidthA");
static_assert(api::Thunk<&GetCharABCWidthsA>::nargs == 4, "GetCharABCWidthsA");
static_assert(api::Thunk<&GetCharABCWidthsW>::nargs == 4, "GetCharABCWidthsW");
static_assert(api::Thunk<&GetCharABCWidthsI>::nargs == 5, "GetCharABCWidthsI");
static_assert(api::Thunk<&GetCharWidthW>::nargs == 4, "GetCharWidthW");
static_assert(api::Thunk<&GetCharWidthI>::nargs == 5, "GetCharWidthI");
static_assert(api::Thunk<&GetCharacterPlacementW>::nargs == 6, "GetCharacterPlacementW");
static_assert(api::Thunk<&GetCharacterPlacementA>::nargs == 6, "GetCharacterPlacementA");
static_assert(api::Thunk<&GetFontLanguageInfo>::nargs == 1, "GetFontLanguageInfo");
static_assert(api::Thunk<&TranslateCharsetInfo>::nargs == 3, "TranslateCharsetInfo");
static_assert(api::Thunk<&GetGlyphOutlineW>::nargs == 7, "GetGlyphOutlineW");
static_assert(api::Thunk<&GetGlyphOutlineA>::nargs == 7, "GetGlyphOutlineA");
static_assert(api::Thunk<&GetOutlineTextMetricsA>::nargs == 3, "GetOutlineTextMetricsA");
static_assert(api::Thunk<&GetOutlineTextMetricsW>::nargs == 3, "GetOutlineTextMetricsW");
static_assert(api::Thunk<&GetGlyphIndicesA>::nargs == 5, "GetGlyphIndicesA");
static_assert(api::Thunk<&GetGlyphIndicesW>::nargs == 5, "GetGlyphIndicesW");
static_assert(api::Thunk<&GetTextCharset>::nargs == 1, "GetTextCharset");
static_assert(api::Thunk<&GetTextCharsetInfo>::nargs == 3, "GetTextCharsetInfo");
static_assert(api::Thunk<&GetCharWidth32A>::nargs == 4, "GetCharWidth32A");
static_assert(api::Thunk<&GetCharWidth32W>::nargs == 4, "GetCharWidth32W");
static_assert(api::Thunk<&GetFontData>::nargs == 5, "GetFontData");
static_assert(api::Thunk<&GetKerningPairsW>::nargs == 3, "GetKerningPairsW");
static_assert(api::Thunk<&GetKerningPairsA>::nargs == 3, "GetKerningPairsA");
static_assert(api::Thunk<&GetKerningPairsA>::nargs == 3, "GetKerningPairs");
static_assert(api::Thunk<&GetFontUnicodeRanges>::nargs == 2, "GetFontUnicodeRanges");
static_assert(api::Thunk<&GetTextExtentExPointW>::nargs == 7, "GetTextExtentExPointW");
static_assert(api::Thunk<&GetTextExtentExPointI>::nargs == 7, "GetTextExtentExPointI");
static_assert(api::Thunk<&GetTextExtentPointI>::nargs == 4, "GetTextExtentPointI");
static_assert(api::Thunk<&GetCharABCWidthsFloatA>::nargs == 4, "GetCharABCWidthsFloatA");
static_assert(api::Thunk<&GetCharABCWidthsFloatW>::nargs == 4, "GetCharABCWidthsFloatW");
static_assert(api::Thunk<&GetCharWidthFloatA>::nargs == 4, "GetCharWidthFloatA");
static_assert(api::Thunk<&GetCharWidthFloatW>::nargs == 4, "GetCharWidthFloatW");
static_assert(api::Thunk<&EnumFontFamiliesExW>::nargs == 5, "EnumFontFamiliesExW");
static_assert(api::Thunk<&EnumFontsA>::nargs == 4, "EnumFontsA");
static_assert(api::Thunk<&GetTextExtentExPointA>::nargs == 7, "GetTextExtentExPointA");
static_assert(api::Thunk<&GetTextFaceA>::nargs == 3, "GetTextFaceA");
static_assert(api::Thunk<&GetRasterizerCaps>::nargs == 2, "GetRasterizerCaps");
static_assert(api::Thunk<&GetBkColor>::nargs == 1, "GetBkColor");
static_assert(api::Thunk<&GetBkMode>::nargs == 1, "GetBkMode");
static_assert(api::Thunk<&GetTextAlign>::nargs == 1, "GetTextAlign");
static_assert(api::Thunk<&GetPolyFillMode>::nargs == 1, "GetPolyFillMode");
static_assert(api::Thunk<&CreateRectRgn>::nargs == 4, "CreateRectRgn");
static_assert(api::Thunk<&CreatePolygonRgn>::nargs == 3, "CreatePolygonRgn");
static_assert(api::Thunk<&FloodFill>::nargs == 4, "FloodFill");
static_assert(api::Thunk<&CreateEllipticRgn>::nargs == 4, "CreateEllipticRgn");
static_assert(api::Thunk<&CreateRoundRectRgn>::nargs == 6, "CreateRoundRectRgn");
static_assert(api::Thunk<&SetRectRgn>::nargs == 5, "SetRectRgn");
static_assert(api::Thunk<&CombineRgn>::nargs == 4, "CombineRgn");
static_assert(api::Thunk<&LPtoDP>::nargs == 3, "LPtoDP");
static_assert(api::Thunk<&GetCurrentPositionEx>::nargs == 2, "GetCurrentPositionEx");
static_assert(api::Thunk<&GetViewportExtEx>::nargs == 2, "GetViewportExtEx");
static_assert(api::Thunk<&SetViewportExtEx>::nargs == 4, "SetViewportExtEx");
static_assert(api::Thunk<&GetWindowExtEx>::nargs == 2, "GetWindowExtEx");
static_assert(api::Thunk<&SetWindowExtEx>::nargs == 4, "SetWindowExtEx");
static_assert(api::Thunk<&PtVisible>::nargs == 3, "PtVisible");
static_assert(api::Thunk<&RectVisible>::nargs == 2, "RectVisible");
static_assert(api::Thunk<&ExtTextOutA>::nargs == 8, "ExtTextOutA");
static_assert(api::Thunk<&Escape>::nargs == 5, "Escape");
static_assert(api::Thunk<&AbortDoc>::nargs == 1, "AbortDoc");
static_assert(api::Thunk<&GetNearestColor>::nargs == 2, "GetNearestColor");
static_assert(api::Thunk<&GetSystemPaletteUse>::nargs == 1, "GetSystemPaletteUse");
static_assert(api::Thunk<&SetSystemPaletteUse>::nargs == 2, "SetSystemPaletteUse");
static_assert(api::Thunk<&SetBkColor>::nargs == 2, "SetBkColor");
static_assert(api::Thunk<&GetSystemPaletteEntries>::nargs == 4, "GetSystemPaletteEntries");
static_assert(api::Thunk<&UnrealizeObject>::nargs == 1, "UnrealizeObject");
static_assert(api::Thunk<&PatBlt>::nargs == 6, "PatBlt");
static_assert(api::Thunk<&GetMapMode>::nargs == 1, "GetMapMode");
static_assert(api::Thunk<&GetCurrentObject>::nargs == 2, "GetCurrentObject");
static_assert(api::Thunk<&OffsetClipRgn>::nargs == 3, "OffsetClipRgn");
static_assert(api::Thunk<&SetTextJustification>::nargs == 3, "SetTextJustification");
static_assert(api::Thunk<&ArcTo>::nargs == 9, "ArcTo");
static_assert(api::Thunk<&SetArcDirection>::nargs == 2, "SetArcDirection");
static_assert(api::Thunk<&SetMapperFlags>::nargs == 2, "SetMapperFlags");
static_assert(api::Thunk<&PolylineTo>::nargs == 3, "PolylineTo");
static_assert(api::Thunk<&SetColorAdjustment>::nargs == 2, "SetColorAdjustment");
static_assert(api::Thunk<&PolyDraw>::nargs == 4, "PolyDraw");
static_assert(api::Thunk<&GetClipRgn>::nargs == 2, "GetClipRgn");
static_assert(api::Thunk<&PolyBezierTo>::nargs == 3, "PolyBezierTo");
static_assert(api::Thunk<&ExtSelectClipRgn>::nargs == 3, "ExtSelectClipRgn");
static_assert(api::Thunk<&GetObjectType>::nargs == 1, "GetObjectType");
static_assert(api::Thunk<&EnumMetaFile>::nargs == 4, "EnumMetaFile");
static_assert(api::Thunk<&PlayMetaFile>::nargs == 2, "PlayMetaFile");
static_assert(api::Thunk<&ExtCreatePen>::nargs == 5, "ExtCreatePen");
static_assert(api::Thunk<&GetTextColor>::nargs == 1, "GetTextColor");
static_assert(api::Thunk<&GetROP2>::nargs == 1, "GetROP2");
static_assert(api::Thunk<&CreateBitmap>::nargs == 5, "CreateBitmap");
static_assert(api::Thunk<&CreateBitmapIndirect>::nargs == 1, "CreateBitmapIndirect");
static_assert(api::Thunk<&GetBitmapBits>::nargs == 3, "GetBitmapBits");
static_assert(api::Thunk<&SetBitmapBits>::nargs == 3, "SetBitmapBits");
static_assert(api::Thunk<&D3DKMTCloseAdapter>::nargs == 1, "D3DKMTCloseAdapter");
static_assert(api::Thunk<&D3DKMTCreateDCFromMemory>::nargs == 1, "D3DKMTCreateDCFromMemory");
static_assert(api::Thunk<&D3DKMTCreateDevice>::nargs == 1, "D3DKMTCreateDevice");
static_assert(api::Thunk<&D3DKMTCreateKeyedMutex2>::nargs == 1, "D3DKMTCreateKeyedMutex2");
static_assert(api::Thunk<&D3DKMTDestroyAllocation>::nargs == 1, "D3DKMTDestroyAllocation");
static_assert(api::Thunk<&D3DKMTDestroyDCFromMemory>::nargs == 1, "D3DKMTDestroyDCFromMemory");
static_assert(api::Thunk<&D3DKMTDestroyDevice>::nargs == 1, "D3DKMTDestroyDevice");
static_assert(api::Thunk<&D3DKMTDestroyKeyedMutex>::nargs == 1, "D3DKMTDestroyKeyedMutex");
static_assert(api::Thunk<&D3DKMTDestroySynchronizationObject>::nargs == 1, "D3DKMTDestroySynchronizationObject");
static_assert(api::Thunk<&D3DKMTEscape>::nargs == 1, "D3DKMTEscape");
static_assert(api::Thunk<&D3DKMTOpenAdapterFromLuid>::nargs == 1, "D3DKMTOpenAdapterFromLuid");
static_assert(api::Thunk<&D3DKMTOpenResource2>::nargs == 1, "D3DKMTOpenResource2");
static_assert(api::Thunk<&D3DKMTOpenResourceFromNtHandle>::nargs == 1, "D3DKMTOpenResourceFromNtHandle");
static_assert(api::Thunk<&D3DKMTOpenSyncObjectFromNtHandle>::nargs == 1, "D3DKMTOpenSyncObjectFromNtHandle");
static_assert(api::Thunk<&D3DKMTOpenSynchronizationObject>::nargs == 1, "D3DKMTOpenSynchronizationObject");
static_assert(api::Thunk<&D3DKMTQueryResourceInfo>::nargs == 1, "D3DKMTQueryResourceInfo");
static_assert(api::Thunk<&GetICMProfileW>::nargs == 3, "GetICMProfileW");
static_assert(api::Thunk<&GetICMProfileA>::nargs == 3, "GetICMProfileA");
static_assert(api::Thunk<&SetICMMode>::nargs == 2, "SetICMMode");
static_assert(api::Thunk<&SetICMProfileA>::nargs == 2, "SetICMProfileA");
static_assert(api::Thunk<&SetICMProfileW>::nargs == 2, "SetICMProfileW");
static_assert(api::Thunk<&EnumICMProfilesA>::nargs == 3, "EnumICMProfilesA");
static_assert(api::Thunk<&EnumICMProfilesW>::nargs == 3, "EnumICMProfilesW");
static_assert(api::Thunk<&SetPixelV>::nargs == 4, "SetPixelV");
static_assert(api::Thunk<&PolyPolygon>::nargs == 4, "PolyPolygon");
static_assert(api::Thunk<&AngleArc>::nargs == 6, "AngleArc");
// DrawEscape(HDC, INT, INT, LPCSTR) takes 4; the C++ function declares an unused fifth.
static_assert(api::Thunk<&DrawEscape>::nargs == 5, "DrawEscape");
static_assert(api::Thunk<&CreateDiscardableBitmap>::nargs == 3, "CreateDiscardableBitmap");
static_assert(api::Thunk<&SetDIBits>::nargs == 7, "SetDIBits");
static_assert(api::Thunk<&Polygon>::nargs == 3, "Polygon");
static_assert(api::Thunk<&Ellipse>::nargs == 5, "Ellipse");
static_assert(api::Thunk<&InvertRgn>::nargs == 2, "InvertRgn");
static_assert(api::Thunk<&RoundRect>::nargs == 7, "RoundRect");
static_assert(api::Thunk<&FillRgn>::nargs == 3, "FillRgn");
static_assert(api::Thunk<&ExtTextOutW>::nargs == 8, "ExtTextOutW");
static_assert(api::Thunk<&UpdateColors>::nargs == 1, "UpdateColors");
static_assert(api::Thunk<&GetDCPenColor>::nargs == 1, "GetDCPenColor");
static_assert(api::Thunk<&GetTextCharacterExtra>::nargs == 1, "GetTextCharacterExtra");
static_assert(api::Thunk<&GetDCBrushColor>::nargs == 1, "GetDCBrushColor");
static_assert(api::Thunk<&GetArcDirection>::nargs == 1, "GetArcDirection");
static_assert(api::Thunk<&OffsetRgn>::nargs == 3, "OffsetRgn");
static_assert(api::Thunk<&SetDCBrushColor>::nargs == 2, "SetDCBrushColor");
static_assert(api::Thunk<&GetBrushOrgEx>::nargs == 2, "GetBrushOrgEx");
static_assert(api::Thunk<&GetRandomRgn>::nargs == 3, "GetRandomRgn");
static_assert(api::Thunk<&SetDCPenColor>::nargs == 2, "SetDCPenColor");
static_assert(api::Thunk<&Arc>::nargs == 9, "Arc");
static_assert(api::Thunk<&Pie>::nargs == 9, "Pie");
static_assert(api::Thunk<&PolyTextOutA>::nargs == 3, "PolyTextOutA");
static_assert(api::Thunk<&SetWorldTransform>::nargs == 2, "SetWorldTransform");
static_assert(api::Thunk<&GetGraphicsMode>::nargs == 1, "GetGraphicsMode");
static_assert(api::Thunk<&SetMetaRgn>::nargs == 1, "SetMetaRgn");
static_assert(api::Thunk<&GetWorldTransform>::nargs == 2, "GetWorldTransform");
static_assert(api::Thunk<&GetMiterLimit>::nargs == 2, "GetMiterLimit");
static_assert(api::Thunk<&SetMiterLimit>::nargs == 3, "SetMiterLimit");
static_assert(api::Thunk<&GetBoundsRect>::nargs == 3, "GetBoundsRect");
static_assert(api::Thunk<&SetBoundsRect>::nargs == 3, "SetBoundsRect");
static_assert(api::Thunk<&GdiTransparentBlt>::nargs == 11, "GdiTransparentBlt");
static_assert(api::Thunk<&GdiAlphaBlend>::nargs == 11, "GdiAlphaBlend");
static_assert(api::Thunk<&GdiGradientFill>::nargs == 6, "GdiGradientFill");
static_assert(api::Thunk<&GetRegionData>::nargs == 3, "GetRegionData");
static_assert(api::Thunk<&ExtCreateRegion>::nargs == 3, "ExtCreateRegion");
static_assert(api::Thunk<&CreatePolyPolygonRgn>::nargs == 4, "CreatePolyPolygonRgn");
static_assert(api::Thunk<&ResizePalette>::nargs == 2, "ResizePalette");
static_assert(api::Thunk<&PaintRgn>::nargs == 2, "PaintRgn");
static_assert(api::Thunk<&PolyBezier>::nargs == 3, "PolyBezier");
static_assert(api::Thunk<&EqualRgn>::nargs == 2, "EqualRgn");
static_assert(api::Thunk<&GetRgnBox>::nargs == 2, "GetRgnBox");
static_assert(api::Thunk<&PtInRegion>::nargs == 3, "PtInRegion");
static_assert(api::Thunk<&RectInRegion>::nargs == 2, "RectInRegion");
static_assert(api::Thunk<&GetDeviceGammaRamp>::nargs == 2, "GetDeviceGammaRamp");
static_assert(api::Thunk<&SetDeviceGammaRamp>::nargs == 2, "SetDeviceGammaRamp");
static_assert(api::Thunk<&Chord>::nargs == 9, "Chord");
static_assert(api::Thunk<&PlgBlt>::nargs == 10, "PlgBlt");
static_assert(api::Thunk<&PolyPolyline>::nargs == 4, "PolyPolyline");
static_assert(api::Thunk<&FrameRgn>::nargs == 5, "FrameRgn");
static_assert(api::Thunk<&MaskBlt>::nargs == 12, "MaskBlt");
static_assert(api::Thunk<&Polyline>::nargs == 3, "Polyline");
static_assert(api::Thunk<&ExtFloodFill>::nargs == 5, "ExtFloodFill");
static_assert(api::Thunk<&PolyTextOutW>::nargs == 3, "PolyTextOutW");
static_assert(api::Thunk<&D3DKMTReleaseProcessVidPnSourceOwners>::nargs == 1, "D3DKMTReleaseProcessVidPnSourceOwners");
static_assert(api::Thunk<&D3DKMTWaitForVerticalBlankEvent>::nargs == 1, "D3DKMTWaitForVerticalBlankEvent");
static_assert(api::Thunk<&D3DKMTQueryAdapterInfo>::nargs == 1, "D3DKMTQueryAdapterInfo");
static_assert(api::Thunk<&D3DKMTOpenAdapterFromHdc>::nargs == 1, "D3DKMTOpenAdapterFromHdc");
static_assert(api::Thunk<&D3DKMTSetGammaRamp>::nargs == 1, "D3DKMTSetGammaRamp");
static_assert(api::Thunk<&GdiGetCharDimensions>::nargs == 3, "GdiGetCharDimensions");
static_assert(api::Thunk<&ExtEscape>::nargs == 6, "ExtEscape");
static_assert(api::Thunk<&CreateMetaFileW>::nargs == 1, "CreateMetaFileW");
static_assert(api::Thunk<&SetMetaFileBitsEx>::nargs == 2, "SetMetaFileBitsEx");
static_assert(api::Thunk<&GetMetaFileBitsEx>::nargs == 3, "GetMetaFileBitsEx");
static_assert(api::Thunk<&CopyEnhMetaFileW>::nargs == 2, "CopyEnhMetaFileW");
static_assert(api::Thunk<&DeleteEnhMetaFile>::nargs == 1, "DeleteEnhMetaFile");
static_assert(api::Thunk<&GetEnhMetaFileBits>::nargs == 3, "GetEnhMetaFileBits");
static_assert(api::Thunk<&GetEnhMetaFileHeader>::nargs == 3, "GetEnhMetaFileHeader");
static_assert(api::Thunk<&SetEnhMetaFileBits>::nargs == 2, "SetEnhMetaFileBits");
static_assert(api::Thunk<&PlayEnhMetaFile>::nargs == 3, "PlayEnhMetaFile");
static_assert(api::Thunk<&GetWinMetaFileBits>::nargs == 5, "GetWinMetaFileBits");
static_assert(api::Thunk<&SetWinMetaFileBits>::nargs == 4, "SetWinMetaFileBits");
static_assert(api::Thunk<&LineDDA>::nargs == 6, "LineDDA");
