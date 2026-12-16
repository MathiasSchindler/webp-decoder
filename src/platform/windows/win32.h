#pragma once

#include <stddef.h>
#include <stdint.h>

// The small Win32 import surface used by the SDK-free ARM64 build.
typedef void* WinHandle;
typedef wchar_t WinChar;

#define WIN_IMPORT __declspec(dllimport)
#define WIN_INVALID_HANDLE ((WinHandle)(intptr_t)-1)
#define WIN_UTF8 65001u
#define WIN_MB_ERR_INVALID_CHARS 8u
#define WIN_WC_ERR_INVALID_CHARS 128u
#define WIN_GENERIC_READ 0x80000000u
#define WIN_GENERIC_WRITE 0x40000000u
#define WIN_FILE_SHARE_READ 1u
#define WIN_CREATE_ALWAYS 2u
#define WIN_OPEN_EXISTING 3u
#define WIN_FILE_ATTRIBUTE_NORMAL 128u
#define WIN_PAGE_READONLY 2u
#define WIN_FILE_MAP_READ 4u
#define WIN_STD_OUTPUT_HANDLE ((uint32_t)-11)
#define WIN_STD_ERROR_HANDLE ((uint32_t)-12)
#define WIN_HEAP_ZERO_MEMORY 8u

WIN_IMPORT WinChar* GetCommandLineW(void);
WIN_IMPORT WinChar** CommandLineToArgvW(const WinChar* command, int* argc);
WIN_IMPORT void* LocalFree(void* ptr);
WIN_IMPORT __declspec(noreturn) void ExitProcess(uint32_t status);
WIN_IMPORT uint32_t GetLastError(void);
WIN_IMPORT WinHandle CreateThread(void* security, size_t stack_size, uint32_t (*entry)(void*),
                                  void* context, uint32_t flags, uint32_t* thread_id);
WIN_IMPORT uint32_t WaitForSingleObject(WinHandle handle, uint32_t timeout_ms);
WIN_IMPORT int SwitchToThread(void);

WIN_IMPORT int WideCharToMultiByte(uint32_t cp, uint32_t flags, const WinChar* src, int src_len,
                                 char* dst, int dst_len, const char* fallback, int* used_fallback);
WIN_IMPORT int MultiByteToWideChar(uint32_t cp, uint32_t flags, const char* src, int src_len,
                                 WinChar* dst, int dst_len);

WIN_IMPORT WinHandle CreateFileW(const WinChar* name, uint32_t access, uint32_t share, void* security,
                                 uint32_t creation, uint32_t flags, WinHandle template_file);
WIN_IMPORT int GetFileSizeEx(WinHandle file, int64_t* size);
WIN_IMPORT WinHandle CreateFileMappingW(WinHandle file, void* security, uint32_t protection,
                                       uint32_t size_high, uint32_t size_low, const WinChar* name);
WIN_IMPORT void* MapViewOfFile(WinHandle mapping, uint32_t access, uint32_t offset_high,
                              uint32_t offset_low, size_t size);
WIN_IMPORT int UnmapViewOfFile(const void* address);
WIN_IMPORT WinHandle GetStdHandle(uint32_t id);
WIN_IMPORT int WriteFile(WinHandle file, const void* data, uint32_t size, uint32_t* written, void* overlapped);
WIN_IMPORT int CloseHandle(WinHandle handle);
WIN_IMPORT int QueryPerformanceCounter(int64_t* value);
WIN_IMPORT int QueryPerformanceFrequency(int64_t* value);

WIN_IMPORT WinHandle GetProcessHeap(void);
WIN_IMPORT void* HeapAlloc(WinHandle heap, uint32_t flags, size_t size);
WIN_IMPORT void* HeapReAlloc(WinHandle heap, uint32_t flags, void* ptr, size_t size);
WIN_IMPORT int HeapFree(WinHandle heap, uint32_t flags, void* ptr);
