// The parts of GDI+ used here. Its own headers are only for C++.
#ifndef TOOLBOX_GDIPLUS_H
#define TOOLBOX_GDIPLUS_H
#ifndef UNICODE
#define UNICODE
#endif
#include <windows.h>
typedef struct { float x, y; } PointF;
typedef struct { float x, y, width, height; } RectF;
typedef struct { UINT32 version; void *callback; BOOL no_thread, no_codecs; } GdiplusInput;
#define GP(name, ...) int __stdcall name(__VA_ARGS__)
GP(GdiplusStartup, ULONG_PTR *, const GdiplusInput *, void *);
GP(GdipCreateBitmapFromScan0, INT, INT, INT, INT, BYTE *, void **);
GP(GdipGetImageGraphicsContext, void *, void **);
GP(GdipDisposeImage, void *);
GP(GdipCreateHICONFromBitmap, void *, HICON *);
GP(GdipCreateFromHDC, HDC, void **);
GP(GdipDeleteGraphics, void *);
GP(GdipGraphicsClear, void *, UINT32);
GP(GdipSetSmoothingMode, void *, INT);
GP(GdipSetPixelOffsetMode, void *, INT);
GP(GdipSetInterpolationMode, void *, INT);
GP(GdipScaleWorldTransform, void *, float, float, INT);
GP(GdipSetClipPath, void *, void *, INT);
GP(GdipResetClip, void *);
GP(GdipCreatePath, INT, void **);
GP(GdipDeletePath, void *);
GP(GdipStartPathFigure, void *);
GP(GdipClosePathFigure, void *);
GP(GdipAddPathLine, void *, float, float, float, float);
GP(GdipAddPathBezier, void *, float, float, float, float, float, float, float, float);
GP(GdipAddPathArc, void *, float, float, float, float, float, float);
GP(GdipGetPathWorldBounds, void *, RectF *, void *, void *);
GP(GdipCreateSolidFill, UINT32, void **);
GP(GdipCreateLineBrush, const PointF *, const PointF *, UINT32, UINT32, INT, void **);
GP(GdipDeleteBrush, void *);
GP(GdipFillPath, void *, void *, void *);
GP(GdipCreatePen1, UINT32, float, INT, void **);
GP(GdipSetPenLineCap197819, void *, INT, INT, INT);
GP(GdipSetPenLineJoin, void *, INT);
GP(GdipDeletePen, void *);
GP(GdipDrawPath, void *, void *, void *);
GP(GdipDrawImageRect, void *, void *, float, float, float, float);
GP(GdipSaveImageToFile, void *, const WCHAR *, const CLSID *, const void *);
GP(GdipSetClipRectI, void *, INT, INT, INT, INT, INT);
GP(GdipSaveGraphics, void *, UINT *);
GP(GdipRestoreGraphics, void *, UINT);
GP(GdipFlush, void *, INT);
#undef GP
#define PIXELS_PARGB 0x000E200B // 32 bits, already multiplied by alpha
#define PIXELS_ARGB 0x0026200A
#endif
