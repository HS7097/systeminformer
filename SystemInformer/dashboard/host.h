// SPDX-License-Identifier: MIT
#pragma once

// The provider owns these pointers only for the duration of SiDashboardPublish.
// Only presentation data crosses the boundary; no process handles or command lines.
typedef struct _SI_DASH_ROW
{
    DWORD Pid;
    DWORD Parent;
    ULONG64 Created;
    PCWSTR Image;
    PCWSTR FileName;
    PCWSTR Product;
    PCWSTR Company;
    PCWSTR Description;
    ULONG Icon;
    ULONG Threads;
    ULONG Handles;
    FLOAT Cpu;
    ULONG64 PrivateBytes;
    ULONG64 WorkingSet;
    ULONG64 Read;
    ULONG64 Write;
    ULONG64 DiskRead;
    ULONG64 DiskWrite;
    ULONG64 Received;
    ULONG64 Sent;
    BOOL HasDisk;
    BOOL HasNetwork;
} SI_DASH_ROW;

typedef struct _SI_DASH_TARGET
{
    DWORD Pid;
    ULONG64 Created;
} SI_DASH_TARGET;

typedef struct _SI_DASH_SETTINGS
{
    DWORD Split;
    DWORD Light;
    DWORD Span;
    DWORD Compact;
    DWORD Columns;
    // Borrowed during creation; on save the panel owns this string.
    PCWSTR SensorCsv;
} SI_DASH_SETTINGS;

#ifdef __cplusplus
extern "C" {
#endif

HWND WINAPI SiDashboardCreate(HWND parent, void** context, const SI_DASH_SETTINGS* settings);
BOOL WINAPI SiDashboardListening(void* context, ULONGLONG timestamp);
void WINAPI SiDashboardPublish(void* context, const SI_DASH_ROW* rows, ULONG count,
    FLOAT cpu, const FLOAT* kernel, const FLOAT* user, ULONG processors, ULONGLONG timestamp);
void WINAPI SiDashboardActive(void* context, BOOL selected);
void WINAPI SiDashboardSettings(void* context, SI_DASH_SETTINGS* settings);
void WINAPI SiDashboardDestroy(void* context);
typedef void (WINAPI* SI_DASH_THREAD_CALLBACK)(void* context, DWORD tid, DWORD pid);
void WINAPI SiDashboardThreads(void* context, SI_DASH_THREAD_CALLBACK callback);
HICON WINAPI SiDashboardIcon(ULONG index);
BOOL WINAPI SiDashboardProperties(DWORD pid, ULONG64 created);
// Borrow a stable copy of the targets through the modal menu and any confirmation.
// FALSE means the host could not show the menu; cancellation is handled here.
BOOL WINAPI SiDashboardProcessMenu(HWND owner, const SI_DASH_TARGET* targets, ULONG count, POINT screenPoint);

#ifdef __cplusplus
}
#endif
