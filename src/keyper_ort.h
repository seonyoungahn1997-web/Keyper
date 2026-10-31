#ifndef KEYPER_ORT_H
#define KEYPER_ORT_H
/* ORT's official header declares SAL macros itself when _MSC_VER is absent.
   MinGW has its own SAL definitions. Treat this external header as a system
   header and provide the MS spelling of the calling convention under C11. */
#if defined(__GNUC__)
#pragma GCC system_header
#endif
#if defined(__MINGW32__) && !defined(_stdcall)
#define _stdcall __stdcall
#endif
#include <onnxruntime_c_api.h>
#endif
