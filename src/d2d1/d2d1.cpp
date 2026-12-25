/*
 * d2d1 - Direct2D stub (patch 346)
 * Odin32 compatibility DLL for programs that import d2d1.dll (LibreOffice
 * mergedlo.dll, by ordinal 1 = D2D1CreateFactory).  There is no Direct2D:
 * creating a factory fails with E_NOTIMPL, so callers fall back to GDI.
 */
#include <os2win.h>
#include <math.h>

#define VC_E_NOTIMPL    ((LONG)0x80004001)

extern "C" {

LONG WINAPI D2D1CreateFactory(DWORD factoryType, LPVOID riid, LPVOID pFactoryOptions,
                              LPVOID *ppIFactory)
{
    if(ppIFactory) *ppIFactory = NULL;
    return VC_E_NOTIMPL;
}

/* Patch 348: matrix helpers (ordinals 2-5 as in Windows d2d1.dll; LibreOffice
 * vclplug_winlo.dll imports ordinal 2).  D2D1_MATRIX_3X2_F is six floats
 * m11 m12 m21 m22 dx dy; D2D1_POINT_2F is passed by value (two floats). */
typedef struct { float m11, m12, m21, m22, dx, dy; } VC_MATRIX32;
typedef struct { float x, y; } VC_POINT2F;

void WINAPI D2D1MakeRotateMatrix(float angle, VC_POINT2F center, VC_MATRIX32 *matrix)
{
    double theta = angle * (3.14159265358979323846 / 180.0);
    float  s = (float)sin(theta), c = (float)cos(theta);

    if(!matrix) return;
    matrix->m11 = c;
    matrix->m12 = s;
    matrix->m21 = -s;
    matrix->m22 = c;
    matrix->dx  = center.x - center.x * c + center.y * s;
    matrix->dy  = center.y - center.x * s - center.y * c;
}

void WINAPI D2D1MakeSkewMatrix(float angle_x, float angle_y, VC_POINT2F center, VC_MATRIX32 *matrix)
{
    float tx = (float)tan(angle_x * (3.14159265358979323846 / 180.0));
    float ty = (float)tan(angle_y * (3.14159265358979323846 / 180.0));

    if(!matrix) return;
    matrix->m11 = 1.0f;
    matrix->m12 = ty;
    matrix->m21 = tx;
    matrix->m22 = 1.0f;
    matrix->dx  = -center.y * tx;
    matrix->dy  = -center.x * ty;
}

BOOL WINAPI D2D1IsMatrixInvertible(const VC_MATRIX32 *matrix)
{
    return (matrix->m11 * matrix->m22 - matrix->m21 * matrix->m12) != 0.0f;
}

BOOL WINAPI D2D1InvertMatrix(VC_MATRIX32 *matrix)
{
    VC_MATRIX32 m = *matrix;
    float det = m.m11 * m.m22 - m.m21 * m.m12;

    if(det == 0.0f) return FALSE;
    matrix->m11 =  m.m22 / det;
    matrix->m12 = -m.m12 / det;
    matrix->m21 = -m.m21 / det;
    matrix->m22 =  m.m11 / det;
    matrix->dx  = (m.m21 * m.dy - m.dx * m.m22) / det;
    matrix->dy  = (m.dx * m.m12 - m.m11 * m.dy) / det;
    return TRUE;
}

} // extern "C"
