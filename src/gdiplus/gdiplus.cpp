/*
 * gdiplus - GDI+ stub (patch 346)
 * Odin32 compatibility DLL for programs that import gdiplus.dll (LibreOffice
 * mergedlo.dll, 95 functions).  Patch 699: a small engine for SWT in
 * gpcore699.cpp, all other calls report NotImplemented (Status 6).  GdipAlloc/GdipFree
 * are real (process heap).  The stack sizes follow the GDI+ flat API; all
 * arguments, including REAL, are 4 bytes on the stack.
 */
#include <os2win.h>

#define GP_NOTIMPLEMENTED   6

#include "gpcore699.cpp"          /* patch 699: what SWT (Eclipse) needs, the rest are stubs */

extern "C" {

LPVOID WINAPI GdipAlloc(ULONG size)
{
    return HeapAlloc(GetProcessHeap(), 0, size);
}

void WINAPI GdipFree(LPVOID ptr)
{
    if(ptr) HeapFree(GetProcessHeap(), 0, ptr);
}


void WINAPI GdiplusShutdown(ULONG token)
{
}































INT WINAPI GdipDrawBezier(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8, DWORD a9, DWORD a10)
{
    return GP_NOTIMPLEMENTED;
}















INT WINAPI GdipSetTextureWrapMode(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipMultiplyTextureTransform(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipSetLineTransform(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateTextureIAI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}







INT WINAPI GdipSetPathGradientWrapMode(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}





INT WINAPI GdipCreatePathGradientFromPath(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipSetPathGradientCenterPoint(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipSetPathGradientPresetBlend(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipCreateHBITMAPFromBitmap(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipAddPathLine2(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}




INT WINAPI GdipCreateBitmapFromGdiDib(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipAddPathBeziers(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}







INT WINAPI GdipGetCellAscent(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipGetEmHeight(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}





/* patch 348: further imports of LibreOffice vclplug_winlo.dll */
INT WINAPI GdipDrawImagePointsRect(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8, DWORD a9, DWORD a10, DWORD a11, DWORD a12)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetDpiX(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetDpiY(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipSetPenEndCap(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPenStartCap(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}





INT WINAPI GdipSetPenDashCap197819(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}





INT WINAPI GdipCloneFontFamily(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipGetFontCollectionFamilyCount(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetFontCollectionFamilyList(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

/* Patch 690: the rest of the flat API. SWT (Eclipse) imports 85 functions that were missing here; it
 * loads its pictures without GDI+ when these report an error. Pointers for results are not touched. */



INT WINAPI GdipAddPathBeziersI(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipAddPathClosedCurve(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipAddPathClosedCurve2(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipAddPathClosedCurve2I(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipAddPathClosedCurveI(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipAddPathCurve(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipAddPathCurve2(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipAddPathCurve2I(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipAddPathCurve3(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipAddPathCurve3I(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipAddPathCurveI(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipAddPathLine2I(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipAddPathPie(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipAddPathPieI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipAddPathPolygon(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipAddPathPolygonI(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipAddPathRectangles(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipAddPathRectanglesI(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipAddPathStringI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipBeginContainer(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipBeginContainer2(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipBeginContainerI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipBitmapSetResolution(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipClearPathMarkers(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCloneBitmapArea(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCloneBitmapAreaI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCloneCustomLineCap(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCloneFont(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCloneImageAttributes(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipClonePen(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCloneRegion(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipClosePathFigures(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCombineRegionPath(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCombineRegionRect(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCombineRegionRectI(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCombineRegionRegion(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipComment(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateAdjustableArrowCap(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateBitmapFromDirectDrawSurface(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateBitmapFromFile(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateBitmapFromFileICM(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateBitmapFromGraphics(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipCreateBitmapFromResource(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateBitmapFromStream(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateBitmapFromStreamICM(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateCachedBitmap(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateCustomLineCap(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}




INT WINAPI GdipCreateFromHDC2(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateFromHWND(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateFromHWNDICM(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateHICONFromBitmap(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateHalftonePalette(void)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipCreateLineBrushFromRect(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateLineBrushFromRectI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateLineBrushFromRectWithAngle(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateLineBrushFromRectWithAngleI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipCreateMatrix3(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateMatrix3I(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateMetafileFromEmf(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateMetafileFromFile(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateMetafileFromStream(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateMetafileFromWmf(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateMetafileFromWmfFile(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreatePath2(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreatePath2I(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreatePathGradient(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreatePathGradientI(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreatePathIter(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}





INT WINAPI GdipCreateRegionRect(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateRegionRectI(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateRegionRgnData(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateStreamOnFile(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipCreateStringFormat(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipCreateTextureIA(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDeleteCachedBitmap(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDeleteCustomLineCap(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDeletePathIter(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}





INT WINAPI GdipDrawBezierI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8, DWORD a9, DWORD a10)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawBeziers(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawBeziersI(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawCachedBitmap(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawClosedCurve(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawClosedCurve2(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawClosedCurve2I(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawClosedCurveI(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawCurve(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawCurve2(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawCurve2I(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawCurve3(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawCurve3I(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawCurveI(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}





INT WINAPI GdipDrawImagePointRect(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8, DWORD a9)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawImagePointRectI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8, DWORD a9)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawImagePoints(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawImagePointsI(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawImagePointsRectI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8, DWORD a9, DWORD a10, DWORD a11, DWORD a12)
{
    return GP_NOTIMPLEMENTED;
}







INT WINAPI GdipDrawPie(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawPieI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8)
{
    return GP_NOTIMPLEMENTED;
}





INT WINAPI GdipDrawRectangles(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipDrawRectanglesI(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipEmfToWmfBits(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipEndContainer(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipEnumerateMetafileDestPoint(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipEnumerateMetafileDestPointI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipEnumerateMetafileDestPoints(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipEnumerateMetafileDestPointsI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipEnumerateMetafileDestRect(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipEnumerateMetafileDestRectI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipEnumerateMetafileSrcRectDestPoint(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipEnumerateMetafileSrcRectDestPointI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipEnumerateMetafileSrcRectDestPoints(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8, DWORD a9)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipEnumerateMetafileSrcRectDestPointsI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8, DWORD a9)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipEnumerateMetafileSrcRectDestRect(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipEnumerateMetafileSrcRectDestRectI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipFillClosedCurve(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipFillClosedCurve2(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipFillClosedCurve2I(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipFillClosedCurveI(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}





INT WINAPI GdipFillPolygon2(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipFillPolygon2I(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipFillRectangles(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipFillRectanglesI(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipFillRegion(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipGetAdjustableArrowCapFillState(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetAdjustableArrowCapHeight(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetAdjustableArrowCapMiddleInset(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetAdjustableArrowCapWidth(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetAllPropertyItems(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipGetCellDescent(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}





INT WINAPI GdipGetCompositingQuality(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetCustomLineCapBaseCap(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetCustomLineCapBaseInset(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetCustomLineCapStrokeCaps(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetCustomLineCapStrokeJoin(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetCustomLineCapType(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetCustomLineCapWidthScale(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetEncoderParameterList(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetEncoderParameterListSize(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipGetFontHeight(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetFontHeightGivenDPI(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipGetGenericFontFamilyMonospace(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetGenericFontFamilySansSerif(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetGenericFontFamilySerif(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetHatchBackgroundColor(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetHatchForegroundColor(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetHatchStyle(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetHemfFromMetafile(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetImageAttributesAdjustedPalette(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetImageBounds(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetImageDecoders(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetImageDecodersSize(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetImageDimension(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetImageEncoders(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetImageEncodersSize(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetImageFlags(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetImageHorizontalResolution(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetImagePalette(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipGetImageRawFormat(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetImageThumbnail(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetImageType(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetImageVerticalResolution(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipGetLineBlend(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetLineBlendCount(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetLineColors(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetLineGammaCorrection(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetLinePresetBlend(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetLinePresetBlendCount(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetLineRect(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetLineRectI(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetLineSpacing(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetLineTransform(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetLineWrapMode(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetLogFontA(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipGetMetafileDownLevelRasterizationLimit(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetMetafileHeaderFromEmf(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetMetafileHeaderFromFile(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetMetafileHeaderFromMetafile(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetMetafileHeaderFromStream(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetMetafileHeaderFromWmf(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetNearestColor(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPageScale(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPageUnit(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathData(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathFillMode(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathGradientBlend(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathGradientBlendCount(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathGradientCenterColor(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathGradientCenterPoint(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathGradientCenterPointI(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathGradientFocusScales(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathGradientGammaCorrection(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathGradientPath(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathGradientPointCount(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathGradientPresetBlend(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathGradientPresetBlendCount(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathGradientRect(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathGradientRectI(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathGradientSurroundColorCount(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathGradientSurroundColorsWithCount(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathGradientTransform(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPathGradientWrapMode(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipGetPathPointsI(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipGetPathWorldBoundsI(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipGetPenColor(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenCompoundArray(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenCompoundCount(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenCustomEndCap(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenCustomStartCap(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenDashArray(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenDashCap197819(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenDashCount(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenDashOffset(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenDashStyle(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenEndCap(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenFillType(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenLineJoin(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenMiterLimit(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenMode(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenStartCap(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenTransform(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenUnit(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPenWidth(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPropertyCount(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPropertyIdList(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPropertyItem(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPropertyItemSize(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetPropertySize(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetRegionBounds(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetRegionBoundsI(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetRegionData(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetRegionDataSize(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipGetRegionScans(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetRegionScansCount(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetRegionScansI(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetRenderingOrigin(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipGetStringFormatAlign(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetStringFormatDigitSubstitution(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipGetStringFormatHotkeyPrefix(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetStringFormatLineAlign(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetStringFormatMeasurableCharacterRangeCount(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetStringFormatTabStopCount(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetStringFormatTabStops(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetStringFormatTrimming(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetTextContrast(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipGetTextureImage(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetTextureTransform(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipGetTextureWrapMode(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipImageForceValidation(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipImageGetFrameCount(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipImageGetFrameDimensionsCount(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipImageGetFrameDimensionsList(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipImageRotateFlip(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipImageSelectActiveFrame(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipIsClipEmpty(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipIsEmptyRegion(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipIsEqualRegion(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipIsMatrixEqual(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipIsMatrixInvertible(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipIsOutlineVisiblePathPointI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipIsStyleAvailable(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipIsVisibleClipEmpty(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipIsVisiblePathPointI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipIsVisiblePoint(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipIsVisiblePointI(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipIsVisibleRect(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipIsVisibleRectI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipIsVisibleRegionPoint(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipIsVisibleRegionPointI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipIsVisibleRegionRect(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipIsVisibleRegionRectI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipLoadImageFromFile(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipLoadImageFromFileICM(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipLoadImageFromStream(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipLoadImageFromStreamICM(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipMeasureCharacterRanges(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipMultiplyLineTransform(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipMultiplyPathGradientTransform(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipMultiplyPenTransform(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipNewInstalledFontCollection(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipPathIterCopyData(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipPathIterEnumerate(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipPathIterGetCount(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipPathIterGetSubpathCount(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipPathIterHasCurve(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipPathIterIsValid(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipPathIterNextMarker(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipPathIterNextMarkerPath(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipPathIterNextPathType(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipPathIterNextSubpath(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipPathIterNextSubpathPath(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipPathIterRewind(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipPlayMetafileRecord(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipPrivateAddMemoryFont(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipRecordMetafile(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipRecordMetafileFileName(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipRecordMetafileFileNameI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipRecordMetafileI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipRecordMetafileStream(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipRecordMetafileStreamI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipRemovePropertyItem(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipResetImageAttributes(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipResetPageTransform(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipResetPathGradientTransform(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipResetPenTransform(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipReversePath(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipRotateLineTransform(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipRotatePathGradientTransform(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipRotatePenTransform(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipRotateTextureTransform(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipSaveAdd(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSaveAddImage(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipSaveImageToFile(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSaveImageToStream(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipScalePathGradientTransform(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipScalePenTransform(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetAdjustableArrowCapFillState(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetAdjustableArrowCapHeight(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetAdjustableArrowCapMiddleInset(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetAdjustableArrowCapWidth(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetClipGraphics(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}





INT WINAPI GdipSetCustomLineCapBaseCap(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetCustomLineCapBaseInset(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetCustomLineCapStrokeCaps(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetCustomLineCapStrokeJoin(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetCustomLineCapWidthScale(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetEmpty(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetImageAttributesCachedBackground(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetImageAttributesColorKeys(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetImageAttributesGamma(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetImageAttributesNoOp(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetImageAttributesOutputChannel(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetImageAttributesOutputChannelColorProfile(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetImageAttributesRemapTable(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetImageAttributesThreshold(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetImageAttributesToIdentity(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetImagePalette(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetInfinite(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetLineBlend(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetLineColors(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetLineGammaCorrection(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetLineLinearBlend(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetLineSigmaBlend(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipSetMetafileDownLevelRasterizationLimit(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPageScale(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPathGradientBlend(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPathGradientCenterColor(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPathGradientCenterPointI(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPathGradientFocusScales(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPathGradientGammaCorrection(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPathGradientLinearBlend(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPathGradientPath(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPathGradientSigmaBlend(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPathGradientSurroundColorsWithCount(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPathGradientTransform(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPathMarker(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipSetPenColor(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPenCompoundArray(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPenCustomEndCap(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPenCustomStartCap(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipSetPenMode(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPenTransform(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetPenUnit(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipSetPropertyItem(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetRenderingOrigin(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetStringFormatAlign(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetStringFormatDigitSubstitution(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipSetStringFormatLineAlign(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetStringFormatMeasurableCharacterRanges(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}


INT WINAPI GdipSetStringFormatTrimming(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipSetTextContrast(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}





INT WINAPI GdipTestControl(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipTransformMatrixPointsI(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipTransformPoints(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipTransformPointsI(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipTransformRegion(DWORD a1, DWORD a2)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipTranslateClip(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipTranslateClipI(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipTranslatePathGradientTransform(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipTranslatePenTransform(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipTranslateRegion(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipTranslateRegionI(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}



INT WINAPI GdipVectorTransformMatrixPointsI(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipWarpPath(DWORD a1, DWORD a2, DWORD a3, DWORD a4, DWORD a5, DWORD a6, DWORD a7, DWORD a8, DWORD a9, DWORD a10)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipWidenPath(DWORD a1, DWORD a2, DWORD a3, DWORD a4)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdipWindingModeOutline(DWORD a1, DWORD a2, DWORD a3)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdiplusNotificationHook(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}

INT WINAPI GdiplusNotificationUnhook(DWORD a1)
{
    return GP_NOTIMPLEMENTED;
}

} // extern "C"
