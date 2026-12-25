#ifndef ODIN_LO398_LINK_H
#define ODIN_LO398_LINK_H
class Win32DllBase;
extern "C" Win32DllBase *Odin398GetKernel();
extern "C" void Odin398SetKernel(Win32DllBase *module);
#endif
