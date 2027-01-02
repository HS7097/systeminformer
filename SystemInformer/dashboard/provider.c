// SPDX-License-Identifier: MIT
#include <phapp.h>
#include <mainwnd.h>
#include <emenu.h>
#include <phsettings.h>
#include <actions.h>
#include <colsetmgr.h>
#include <phplug.h>
#include <procprv.h>
#include <proctree.h>
#include <settings.h>
#include <mainwndp.h>
#include "host.h"

static PH_CALLBACK_REGISTRATION DashboardRegistration;
static PPH_MESSAGE_LOOP_FILTER_ENTRY DashboardKeys;

static BOOLEAN NTAPI PhpDashboardKeys(
    _In_ PMSG Message,
    _In_ PVOID Context
    )
{
    HWND page = (HWND)Context;
    if (Message->message == WM_KEYDOWN && Message->wParam == 'K' &&
        (GetKeyState(VK_CONTROL) & 0x8000) && IsWindowVisible(page) &&
        (Message->hwnd == PhMainWndHandle || IsChild(PhMainWndHandle, Message->hwnd)))
    {
        SetFocus(GetDlgItem(page, 1));
        SendMessage(GetDlgItem(page, 1), EM_SETSEL, 0, -1);
        return TRUE;
    }
    return FALSE;
}

// The published process snapshot is stable during GeneralCallbackProcessProviderUpdatedEvent.
// This walk is synchronous and never passes raw snapshot pointers to the UI.
void WINAPI SiDashboardThreads(void* Context, SI_DASH_THREAD_CALLBACK Callback)
{
    PVOID snapshot;

    if (PhDuplicateProcessInformation(&snapshot))
    {
        PSYSTEM_PROCESS_INFORMATION process = PH_FIRST_PROCESS(snapshot);
        do
        {
            for (ULONG i = 0; i < process->NumberOfThreads; i++)
                Callback(Context, HandleToUlong(process->Threads[i].ClientId.UniqueThread),
                    HandleToUlong(process->UniqueProcessId));
        } while (process = PH_NEXT_PROCESS(process));

        PhFree(snapshot);
    }
}

HICON WINAPI SiDashboardIcon(ULONG Index)
{
    return PhGetImageListIcon(Index, FALSE);
}

BOOL WINAPI SiDashboardProperties(DWORD Pid, ULONG64 Created)
{
    PPH_PROCESS_ITEM item;
    BOOL success = FALSE;

    if (item = PhReferenceProcessItem(UlongToHandle(Pid)))
    {
        if ((ULONG64)item->CreateTime.QuadPart == Created)
        {
            PhMwpShowProcessProperties(item);
            success = TRUE;
        }
        PhDereferenceObject(item);
    }

    return success;
}

// Called at the end of a provider tick, on the provider thread. No sensor,
// disk, network or icon lookups are performed here.
static VOID NTAPI PhpDashboardCapture(
    _In_opt_ PVOID Parameter,
    _In_opt_ PVOID Context
    )
{
    PPH_PROCESS_ITEM* items;
    ULONG count;
    ULONG used = 0;
    SI_DASH_ROW* rows;

    ULONGLONG timestamp = GetTickCount64();
    BOOL diskAvailable = WindowsVersion >= WINDOWS_10_RS3 && !PhIsExecutingInWow64();

    UNREFERENCED_PARAMETER(Parameter);
    if (!SiDashboardListening(Context, timestamp))
        return;
    PhEnumProcessItems(&items, &count);
    rows = PhAllocate(sizeof(SI_DASH_ROW) * (count + 1));

    for (ULONG i = 0; i < count; i++)
    {
        PPH_PROCESS_ITEM item = items[i];
        SI_DASH_ROW* row;

        if (!PH_IS_REAL_PROCESS_ID(item->ProcessId) || (item->State & PH_PROCESS_ITEM_REMOVED))
            continue;

        row = &rows[used++];
        row->Pid = HandleToUlong(item->ProcessId);
        row->Parent = HandleToUlong(item->ParentProcessId);
        row->Created = (ULONG64)item->CreateTime.QuadPart;
        row->Image = PhGetStringOrEmpty(item->ProcessName);
        row->FileName = PhGetStringOrEmpty(item->FileName);
        row->Product = PhGetStringOrEmpty(item->VersionInfo.ProductName);
        row->Company = PhGetStringOrEmpty(item->VersionInfo.CompanyName);
        row->Description = PhGetStringOrEmpty(item->VersionInfo.FileDescription);
        row->Icon = (ULONG)item->SmallIconIndex;
        row->Cpu = item->CpuUsage;
        row->Threads = item->NumberOfThreads;
        row->PrivateBytes = item->VmCounters.PrivateUsage;
        row->WorkingSet = item->WorkingSetPrivateSize;
        row->Read = item->IoCounters.ReadTransferCount;
        row->Write = item->IoCounters.WriteTransferCount;
        row->DiskRead = item->DiskCounters.BytesRead;
        row->DiskWrite = item->DiskCounters.BytesWritten;
        row->Received = item->NetworkCounters.BytesIn;
        row->Sent = item->NetworkCounters.BytesOut;
        row->HasDisk = diskAvailable;
        row->HasNetwork = WindowsVersion >= WINDOWS_11_24H2 && item->QueryHandle != NULL;
    }

    SiDashboardPublish(Context, rows, used, PhCpuKernelUsage + PhCpuUserUsage,
        PhCpusKernelUsage, PhCpusUserUsage, PhSystemProcessorInformation.NumberOfProcessors,
        timestamp);

    PhFree(rows);
    PhDereferenceObjects(items, count);
    PhFree(items);
}

_Function_class_(PH_MAIN_TAB_PAGE_CALLBACK)
BOOLEAN NTAPI SiDashboardPage(
    _In_ PPH_MAIN_TAB_PAGE Page,
    _In_ PH_MAIN_TAB_PAGE_MESSAGE Message,
    _In_opt_ PVOID Parameter1,
    _In_opt_ PVOID Parameter2
    )
{
    SI_DASH_SETTINGS settings;
    PPH_STRING sensorCsv;

    switch (Message)
    {
    case MainTabPageCreateWindow:
        settings.Split = PhGetIntegerSetting(L"DashboardSplit");
        settings.Light = PhGetIntegerSetting(L"DashboardLight");
        settings.Span = PhGetIntegerSetting(L"DashboardSpan");
        settings.Compact = PhGetIntegerSetting(L"DashboardCompact");
        settings.Columns = PhGetIntegerSetting(L"DashboardColumns");
        sensorCsv = PhGetStringSetting(L"DashboardSensorCsv");
        settings.SensorCsv = PhGetString(sensorCsv);
        *(HWND*)Parameter1 = SiDashboardCreate((HWND)Parameter2, &Page->Context, &settings);
        PhDereferenceObject(sensorCsv);
        if (!*(HWND*)Parameter1)
        {
            PhShowMessage((HWND)Parameter2, MB_OK | MB_ICONERROR, L"无法创建监控面板。请切换到原生进程页。");
            return FALSE;
        }
        DashboardKeys = PhRegisterMessageLoopFilter(PhpDashboardKeys, *(HWND*)Parameter1);
        PhRegisterCallback(PhGetGeneralCallback(GeneralCallbackProcessProviderUpdatedEvent),
            PhpDashboardCapture, Page->Context, &DashboardRegistration);
        return TRUE;

    case MainTabPageSelected:
        if (Page->Context)
            SiDashboardActive(Page->Context, PtrToUlong(Parameter1) != 0);
        break;

    case MainTabPageSaveSettings:
    case MainTabPageDestroy:
        if (!Page->Context)
            break;
        SiDashboardSettings(Page->Context, &settings);
        PhSetIntegerSetting(L"DashboardSplit", settings.Split);
        PhSetIntegerSetting(L"DashboardLight", settings.Light);
        PhSetIntegerSetting(L"DashboardSpan", settings.Span);
        PhSetIntegerSetting(L"DashboardCompact", settings.Compact);
        PhSetIntegerSetting(L"DashboardColumns", settings.Columns);
        PhSetStringSetting(L"DashboardSensorCsv", settings.SensorCsv);
        if (Message == MainTabPageDestroy)
        {
            PhUnregisterCallback(PhGetGeneralCallback(GeneralCallbackProcessProviderUpdatedEvent),
                &DashboardRegistration);
            if (DashboardKeys)
                PhUnregisterMessageLoopFilter(DashboardKeys);
            SiDashboardDestroy(Page->Context);
            Page->Context = NULL;
            Page->WindowHandle = NULL;
        }
        break;

    default:
        break;
    }

    return FALSE;
}
