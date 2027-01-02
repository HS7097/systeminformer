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

static NTSTATUS PhpDashboardReferenceTarget(
    _In_ const SI_DASH_TARGET* Target,
    _In_ BOOL RequireHandle,
    _Out_ PPH_PROCESS_ITEM* ProcessItem
    )
{
    PPH_PROCESS_ITEM item = PhReferenceProcessItem(UlongToHandle(Target->Pid));
    NTSTATUS status = STATUS_INVALID_CID;

    if (!item)
        return status;

    if (PH_IS_REAL_PROCESS_ID(item->ProcessId) && !(item->State & PH_PROCESS_ITEM_REMOVED) &&
        Target->Created && (ULONG64)item->CreateTime.QuadPart == Target->Created)
    {
        if (item->QueryHandle)
        {
            KERNEL_USER_TIMES times;

            status = PhGetProcessTimes(item->QueryHandle, &times);
            if (NT_SUCCESS(status) && (times.ExitTime.QuadPart || (ULONG64)times.CreateTime.QuadPart != Target->Created))
                status = STATUS_INVALID_CID;
        }
        else
            status = RequireHandle ? STATUS_ACCESS_DENIED : STATUS_SUCCESS;
    }

    if (NT_SUCCESS(status))
        *ProcessItem = item;
    else
        PhDereferenceObject(item);
    return status;
}

BOOL WINAPI SiDashboardProperties(DWORD Pid, ULONG64 Created)
{
    SI_DASH_TARGET target = { Pid, Created };
    PPH_PROCESS_ITEM item;

    if (!NT_SUCCESS(PhpDashboardReferenceTarget(&target, FALSE, &item)))
        return FALSE;

    PhMwpShowProcessProperties(item);
    PhDereferenceObject(item);
    return TRUE;
}

// PhSetClipboardString returns void, so use the checked clipboard calls here.
static BOOL PhpDashboardCopyPids(HWND Owner, const SI_DASH_TARGET* Targets, ULONG Count)
{
    HGLOBAL data = GlobalAlloc(GMEM_MOVEABLE | GMEM_ZEROINIT, Count * (PH_INT32_STR_LEN_1 + 2) * sizeof(WCHAR));
    PWSTR cursor;
    BOOL copied = FALSE;

    if (!data)
        return FALSE;
    if (cursor = GlobalLock(data))
    {
        for (ULONG i = 0; i < Count; i++)
        {
            if (i)
            {
                *cursor++ = L'\r';
                *cursor++ = L'\n';
            }
            PhPrintUInt32(cursor, Targets[i].Pid);
            cursor += PhCountStringZ(cursor);
        }
        GlobalUnlock(data);

        if (OpenClipboard(Owner))
        {
            if (EmptyClipboard() && SetClipboardData(CF_UNICODETEXT, data))
            {
                data = NULL; // Ownership transferred to the clipboard.
                copied = TRUE;
            }
            if (!CloseClipboard())
                copied = FALSE;
        }
    }
    if (data)
        GlobalFree(data);
    return copied;
}

BOOL WINAPI SiDashboardProcessMenu(HWND Owner, const SI_DASH_TARGET* Targets, ULONG Count, POINT ScreenPoint)
{
    HMENU menu;
    ULONG command;
    DWORD error;
    PPH_PROCESS_ITEM* items;
    ULONG used = 0;

    if (!IsWindow(Owner) || !Targets || !Count || Count > ULONG_MAX / ((PH_INT32_STR_LEN_1 + 2) * sizeof(WCHAR)))
        return FALSE;
    if (!(menu = CreatePopupMenu()))
        return FALSE;

    if ((Count == 1 && (
        !AppendMenuW(menu, MF_STRING, ID_PROCESS_PROPERTIES, L"属性(&P)") ||
        !AppendMenuW(menu, MF_STRING, ID_PROCESS_OPENFILELOCATION, L"打开文件所在位置(&O)"))) ||
        !AppendMenuW(menu, MF_STRING, ID_PROCESS_COPY, Count == 1 ? L"复制 PID(&C)" : L"复制全部 PID(&C)") ||
        !AppendMenuW(menu, MF_SEPARATOR, 0, NULL) ||
        !AppendMenuW(menu, MF_STRING, ID_PROCESS_TERMINATE, Count == 1 ? L"结束进程(&E)…" :
            PhaFormatString(L"结束所选应用的 %lu 个进程(&E)…", Count)->Buffer))
    {
        DestroyMenu(menu);
        return FALSE;
    }

    SetLastError(ERROR_SUCCESS);
    command = TrackPopupMenu(menu, TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        ScreenPoint.x, ScreenPoint.y, 0, Owner, NULL);
    error = GetLastError();
    if (!DestroyMenu(menu) || !IsWindow(Owner))
        return FALSE;
    if (!command)
    {
        // Cancellation also returns zero. Nested messages can leave unrelated
        // last-error values behind, so only report explicit popup failures.
        return error != ERROR_POPUP_ALREADY_ACTIVE && error != ERROR_INVALID_MENU_HANDLE &&
            error != ERROR_INVALID_WINDOW_HANDLE && error != ERROR_NOT_ENOUGH_MEMORY && error != ERROR_OUTOFMEMORY;
    }

    // Resolve the entire selection after the menu's nested message loop. For
    // termination, retain each verified QueryHandle via its item until SI has
    // finished confirmation, any elevation prompt and its PID-based operation.
    items = PhAllocate(sizeof(PPH_PROCESS_ITEM) * Count);
    for (; used < Count; used++)
    {
        NTSTATUS status = PhpDashboardReferenceTarget(&Targets[used], command == ID_PROCESS_TERMINATE, &items[used]);
        if (!NT_SUCCESS(status))
        {
            if (status == STATUS_INVALID_CID)
                PhShowMessage(Owner, MB_OK | MB_ICONWARNING, L"PID %lu 的原进程已退出或已更换。请重新选择。", Targets[used].Pid);
            else
                PhShowStatus(Owner, PhaFormatString(L"无法核实 PID %lu 的进程身份，已取消操作。", Targets[used].Pid)->Buffer, status, 0);
            goto Cleanup;
        }
    }

    switch (command)
    {
    case ID_PROCESS_PROPERTIES:
        PhMwpShowProcessProperties(items[0]);
        break;
    case ID_PROCESS_OPENFILELOCATION:
        {
            PPH_STRING fileName;
            NTSTATUS status = PhGetProcessItemFileNameWin32(items[0], &fileName);
            if (NT_SUCCESS(status))
            {
                PhShellExecuteUserString(Owner, SETTING_FILE_BROWSE_EXECUTABLE, PhGetString(fileName),
                    FALSE, L"请检查文件资源管理器的路径设置。");
                PhDereferenceObject(fileName);
            }
            else
                PhShowStatus(Owner, L"无法定位进程文件。", status, 0);
        }
        break;
    case ID_PROCESS_COPY:
        if (!PhpDashboardCopyPids(Owner, Targets, Count))
            PhShowMessage(Owner, MB_OK | MB_ICONERROR, L"无法将 PID 复制到剪贴板。");
        break;
    case ID_PROCESS_TERMINATE:
        if (PhGetIntegerSetting(SETTING_ENABLE_WARNINGS) ||
            PhShowMessage(Owner, MB_YESNO | MB_ICONWARNING | MB_DEFBUTTON2,
                L"确定结束%s吗？未保存的数据将丢失，结束关键进程可能导致系统关机。",
                Count == 1 ? PhaFormatString(L" %s（PID %lu）", items[0]->ProcessName->Buffer, Targets[0].Pid)->Buffer :
                    PhaFormatString(L"所选应用的 %lu 个进程", Count)->Buffer) == IDYES)
            PhUiTerminateProcesses(Owner, items, Count);
        break;
    }

Cleanup:
    PhDereferenceObjects(items, used);
    PhFree(items);
    return TRUE;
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
        row->Handles = item->NumberOfHandles;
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
