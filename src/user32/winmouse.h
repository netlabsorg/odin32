/* $Id: winmouse.h,v 1.9 2003-07-28 11:27:51 sandervl Exp $ */
/*
 * Mouse handler for DINPUT
 *
 * Copyright 1999 Sander van Leeuwen
 *
 *
 * Project Odin Software License can be found in LICENSE.TXT
 *
 */
#ifndef __WINMOUSE_H__
#define __WINMOUSE_H__

ULONG GetMouseKeyState();

// DirectDraw mouse scaling (see OdinSetDDrawMouseScale in winuser32.h).
// Coordinates are changed in place; return nonzero if scaling is active.
int DDMouseScaleClient(ULONG hwndWin32, LONG *px, LONG *py);  // client coords of hwndWin32
int DDMouseScaleScreen(LONG *px, LONG *py);                    // Win32 screen coords
int DDMouseUnscaleScreen(LONG *px, LONG *py);
// Game size while a stretched DirectDraw game is registered: for hwndWin32 == 0
// (screen metrics) or the game window itself. Returns nonzero if active.
int DDGetGameSize(ULONG hwndWin32, LONG *pw, LONG *ph);
// Nonzero if the return address lies in the program's own EXE image: only the
// game itself gets game coordinates, Odin's own code keeps the real ones.
int DDCallerIsApp(ULONG retAddr);
#define DD_CALLER_IS_APP() DDCallerIsApp((ULONG)__builtin_return_address(0))

// Child windows of a stretched DirectDraw game window (edit fields in game
// menus): their game coordinates are scaled to the real window. Returns 1 and
// the factors (real / game) if hwndOS2Parent is the game window's PM window.
int DDChildScale(ULONG hwndOS2Parent, LONG *pRealW, LONG *pRealH, LONG *pGameW, LONG *pGameH);

#endif //__WINMOUSE_H__
