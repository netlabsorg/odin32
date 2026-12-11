/* $Id: directory.h,v 1.2 1999-12-09 11:59:28 sandervl Exp $ */
#ifndef __FILEIO_H__
#define __FILEIO_H__

void InitDirectories();

char *InternalGetWindowsDirectoryA();
char *InternalGetSystemDirectoryA();
char *InternalGetWinSystemDirectoryA();

#endif //__FILEIO_H__
 