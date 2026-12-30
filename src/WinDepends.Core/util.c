/*
*  File: util.c
*
*  Created on: Aug 04, 2024
*
*  Modified on: Dec 30, 2026
*
*      Project: WinDepends.Core
*
*      Author: WinDepends dev team
*/

#include "global.h"

SUP_CONTEXT gsup;

// Debug indicators.
int g_failures = 0;
int g_live = 0;
int g_allocs = 0;
int g_failAt = 0;

typedef BOOL(WINAPI* pfnMiniDumpWriteDump)(
    _In_ HANDLE hProcess,
    _In_ DWORD ProcessId,
    _In_ HANDLE hFile,
    _In_ MINIDUMP_TYPE DumpType,
    _In_opt_ PMINIDUMP_EXCEPTION_INFORMATION ExceptionParam,
    _In_opt_ PMINIDUMP_USER_STREAM_INFORMATION UserStreamParam,
    _In_opt_ PMINIDUMP_CALLBACK_INFORMATION CallbackParam);

BOOL ex_write_dump(
    _In_ EXCEPTION_POINTERS* ExceptionPointers,
    _In_ LPCWSTR lpFileName
)
{
    BOOL bResult = FALSE;
    HMODULE hDbgHelp;
    HANDLE hFile;
    WCHAR szTempPath[MAX_PATH + 4];
    WCHAR szBaseName[MAX_PATH];
    WCHAR szFileName[MAX_PATH * 2];
    WCHAR szDbg[MAX_PATH * 2];
    WCHAR* pLeaf, * pDot;
    const WCHAR* p;
    UINT cch;
    SYSTEMTIME st;
    MINIDUMP_EXCEPTION_INFORMATION mdei;
    pfnMiniDumpWriteDump pMiniDumpWriteDump;

    if (ExceptionPointers == NULL || lpFileName == NULL || *lpFileName == 0)
        return FALSE;

    // Resolve / load dbghelp
    hDbgHelp = GetModuleHandle(TEXT("dbghelp.dll"));
    if (hDbgHelp == NULL) {
        RtlSecureZeroMemory(szDbg, sizeof(szDbg));
        cch = GetSystemDirectory(szDbg, MAX_PATH);
        if (cch == 0 || cch >= MAX_PATH)
            return FALSE;
        if (FAILED(StringCchCat(szDbg, ARRAYSIZE(szDbg), L"\\dbghelp.dll")))
            return FALSE;
        hDbgHelp = LoadLibraryEx(szDbg, 0, 0);
        if (hDbgHelp == NULL)
            return FALSE;
    }

    pMiniDumpWriteDump = (pfnMiniDumpWriteDump)GetProcAddress(hDbgHelp, "MiniDumpWriteDump");
    if (pMiniDumpWriteDump == NULL)
        return FALSE;

    // Get temp directory
    RtlSecureZeroMemory(szTempPath, sizeof(szTempPath));
    cch = GetTempPath(ARRAYSIZE(szTempPath), szTempPath);
    if (cch == 0 || cch >= ARRAYSIZE(szTempPath))
        return FALSE;

    // Extract leaf name
    pLeaf = (WCHAR*)lpFileName;
    for (p = lpFileName; *p; ++p) {
        if (*p == L'\\' || *p == L'/')
            pLeaf = (WCHAR*)(p + 1);
    }

    // Copy leaf into base name buffer
    RtlSecureZeroMemory(szBaseName, sizeof(szBaseName));
    if (FAILED(StringCchCopy(szBaseName, ARRAYSIZE(szBaseName), pLeaf)))
        return FALSE;

    // Remove extension (last dot after last slash already handled)
    pDot = NULL;
    for (pLeaf = szBaseName; *pLeaf; ++pLeaf) {
        if (*pLeaf == L'.')
            pDot = pLeaf;
    }
    if (pDot)
        *pDot = 0;

    if (szBaseName[0] == 0)
        if (FAILED(StringCchCopy(szBaseName, ARRAYSIZE(szBaseName), L"dump")))
            return FALSE;

    GetLocalTime(&st);

    // Compose final file name in temp directory
    // <temp>\<base>_YYYYMMDD_HHMMSS_PID_TID.exception.dmp
    RtlSecureZeroMemory(szFileName, sizeof(szFileName));
    if (FAILED(StringCchPrintf(
        szFileName,
        ARRAYSIZE(szFileName),
        L"%ws%ws_%04u%02u%02u_%02u%02u%02u_%u_%u_exception.dmp",
        szTempPath,
        szBaseName,
        (UINT)st.wYear, (UINT)st.wMonth, (UINT)st.wDay,
        (UINT)st.wHour, (UINT)st.wMinute, (UINT)st.wSecond,
        (UINT)GetCurrentProcessId(),
        (UINT)GetCurrentThreadId())))
    {
        return FALSE;
    }

    hFile = CreateFile(szFileName,
        GENERIC_WRITE,
        0,
        NULL,
        CREATE_ALWAYS,
        FILE_ATTRIBUTE_TEMPORARY,
        NULL);
    if (hFile == INVALID_HANDLE_VALUE)
        return FALSE;

    mdei.ThreadId = GetCurrentThreadId();
    mdei.ExceptionPointers = ExceptionPointers;
    mdei.ClientPointers = FALSE;

    bResult = pMiniDumpWriteDump(
        GetCurrentProcess(),
        GetCurrentProcessId(),
        hFile,
        MiniDumpNormal,
        &mdei,
        NULL,
        NULL);

    CloseHandle(hFile);

    return bResult;
}

int ex_filter_dbg(
    _In_ WCHAR* fileName,
    _In_ unsigned int code,
    _In_ struct _EXCEPTION_POINTERS* ep
)
{
    if (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR)
    {
        ex_write_dump(ep, fileName);
        return EXCEPTION_EXECUTE_HANDLER;
    }
    else
    {
        return EXCEPTION_CONTINUE_SEARCH;
    };
}

int ex_filter(
    _In_ unsigned int code,
    _In_ struct _EXCEPTION_POINTERS* ep
)
{
    UNREFERENCED_PARAMETER(ep);

    if (code == EXCEPTION_ACCESS_VIOLATION || code == EXCEPTION_IN_PAGE_ERROR)
    {
        return EXCEPTION_EXECUTE_HANDLER;
    }
    else
    {
        return EXCEPTION_CONTINUE_SEARCH;
    };
}

LPVOID heap_calloc(_In_opt_ HANDLE heap, _In_ SIZE_T size)
{
    HANDLE hHeap = (heap == NULL) ? GetProcessHeap() : heap;
    LPVOID p;

#ifdef _DEBUG
    if (++g_allocs == g_failAt)
        return NULL;
#endif

    p = HeapAlloc(hHeap, HEAP_ZERO_MEMORY, size);

#ifdef _DEBUG
    if (p)
        ++g_live;
#endif
    return p;
}

BOOL heap_free(_In_opt_ HANDLE heap, _In_ LPVOID memory)
{
    HANDLE hHeap = (heap == NULL) ? GetProcessHeap() : heap;
#ifdef _DEBUG
    --g_live;
#endif
    return HeapFree(hHeap, 0, memory);
}

static BOOL send_buffer(
    _In_ SOCKET s,
    _In_reads_bytes_(length) const char* buffer,
    _In_ SIZE_T length,
    _Out_opt_ PSIZE_T bytesSent)
{
    int chunk;
    int result;
    SIZE_T offset = 0;
    SIZE_T remaining;

    while (offset < length) {

        remaining = length - offset;
        chunk = (remaining > INT_MAX) ? INT_MAX : (int)remaining;

        result = send(s, buffer + offset, chunk, 0);
        if (result == SOCKET_ERROR) {

            if (WSAGetLastError() == WSAEINTR)
                continue;

            if (bytesSent)
                *bytesSent = offset;
            return FALSE;
        }

        if (result == 0) {
            if (bytesSent)
                *bytesSent = offset;
            return FALSE;
        }

        offset += (SIZE_T)result;
    }

    if (bytesSent)
        *bytesSent = offset;

    return TRUE;
}

int sendstring_plaintext_no_track(
    _In_ SOCKET s,
    _In_ const wchar_t* Buffer
)
{
    SIZE_T length;

    length = wcslen(Buffer);
    if (length > SIZE_MAX / sizeof(WCHAR))
        return FALSE;

    length *= sizeof(WCHAR);
    return send_buffer(s, (const char*)Buffer, length, NULL);
}

int sendstring_plaintext(
    _In_ SOCKET s,
    _In_ const wchar_t* Buffer,
    _In_opt_ pmodule_ctx context
)
{
    SIZE_T length;
    SIZE_T bytesSent = 0;
    LARGE_INTEGER startCount, endCount;
    LONG64 timeTaken;
    BOOL enableStats, sendSucceeded;

    length = wcslen(Buffer);
    if (length > SIZE_MAX / sizeof(WCHAR))
        return SOCKET_ERROR;

    length *= sizeof(WCHAR);
    enableStats = ((context != NULL) && context->enable_call_stats);

    startCount.QuadPart = 0;
    if (enableStats)
        QueryPerformanceCounter(&startCount);

    sendSucceeded = send_buffer(s, (const char*)Buffer, length, &bytesSent);

    if (enableStats) {
        QueryPerformanceCounter(&endCount);
        timeTaken = (LONG64)((endCount.QuadPart - startCount.QuadPart) *
            1000000 / gsup.PerformanceFrequency.QuadPart);

        context->total_bytes_sent += bytesSent;
        context->total_send_calls += 1;
        context->total_time_spent += timeTaken;
    }

    if (!sendSucceeded)
        return SOCKET_ERROR;
    return (bytesSent > INT_MAX) ? INT_MAX : (int)bytesSent;;
}

unsigned long strtoul_w(
    _In_ const wchar_t* s)
{
    unsigned long long	a = 0;
    wchar_t			c;

    if (s == 0)
        return 0;

    while (*s != 0) {
        c = *s;
        if (_isdigit_w(c))
            a = (a * 10) + (c - L'0');
        else
            break;

        if (a > ULONG_MAX)
            return ULONG_MAX;

        s++;
    }
    return (unsigned long)a;
}

wchar_t* _filepath_w(
    _In_ const wchar_t* fname,
    _Out_ wchar_t* fpath)
{
    wchar_t* p = (wchar_t*)fname, * p0 = (wchar_t*)fname, * p1 = (wchar_t*)fpath;

    if ((fname == 0) || (fpath == NULL))
        return 0;

    while (*fname != L'\0') {
        if (*fname == L'\\')
            p = (wchar_t*)fname + 1;
        fname++;
    }

    while (p0 < p) {
        *p1 = *p0;
        p1++;
        p0++;
    }
    *p1 = 0;

    return fpath;
}

USHORT chk_sum(
    _In_ ULONG partial_sum,
    _In_ PUSHORT source,
    _In_ ULONG length)
{
    while (length--)
    {
        partial_sum += *source++;
        partial_sum = (partial_sum >> 16) + (partial_sum & 0xffff);
    }
    return (USHORT)(((partial_sum >> 16) + partial_sum) & 0xffff);
}

/*
* calc_mapped_file_chksum
*
* Purpose:
*
* Calculate PE file checksum.
*
*/
DWORD calc_mapped_file_chksum(
    _In_ PVOID base_address,
    _In_ ULONG file_length,
    _In_ PUSHORT opt_hdr_chksum
)
{
    USHORT partial_sum;

    partial_sum = chk_sum(0, (PUSHORT)base_address, (file_length + 1) >> 1);
    partial_sum -= (partial_sum < opt_hdr_chksum[0]);
    partial_sum -= opt_hdr_chksum[0];
    partial_sum -= (partial_sum < opt_hdr_chksum[1]);
    partial_sum -= opt_hdr_chksum[1];

    return (ULONG)partial_sum + file_length;
}

/*
* build_knowndlls_list
*
* Purpose:
*
* Read and remember KnownDlls list from object directory.
*
*/
BOOL build_knowndlls_list(
    _In_ BOOL IsWow64
)
{
    BOOL bResult = FALSE;

    NTSTATUS ntStatus = STATUS_UNSUCCESSFUL;
    ULONG returnLength = 0, ctx;

    HANDLE hDirectory = NULL;
    HANDLE hLink = NULL;

    POBJECT_DIRECTORY_INFORMATION pDirInfo;

    UNICODE_STRING usName, usKnownDllsPath;
    OBJECT_ATTRIBUTES objectAttributes;

    SIZE_T cbNameEntry;
    SIZE_T cbMaxName = 0, cbPath;

    PWCH stringBuffer = NULL;
    PWSTR lpKnownDllsDirName;
    PSUP_PATH_ELEMENT_ENTRY dllEntry, dllsHead;

    if (IsWow64) {
        dllsHead = &gsup.KnownDlls32Head;
        lpKnownDllsDirName = L"\\KnownDlls32";
    }
    else {
        dllsHead = &gsup.KnownDllsHead;
        lpKnownDllsDirName = L"\\KnownDlls";
    }

    gsup.RtlInitUnicodeString(&usName, lpKnownDllsDirName);
    InitializeObjectAttributes(&objectAttributes, &usName, OBJ_CASE_INSENSITIVE, NULL, NULL);

    do {

        ntStatus = gsup.NtOpenDirectoryObject(&hDirectory, DIRECTORY_QUERY | DIRECTORY_TRAVERSE, &objectAttributes);
        if (!NT_SUCCESS(ntStatus)) {
            break;
        }

        gsup.RtlInitUnicodeString(&usName, L"KnownDllPath");
        objectAttributes.RootDirectory = hDirectory;

        ntStatus = gsup.NtOpenSymbolicLinkObject(&hLink, SYMBOLIC_LINK_QUERY, &objectAttributes);
        if (!NT_SUCCESS(ntStatus)) {
            break;
        }

        usKnownDllsPath.Buffer = NULL;
        usKnownDllsPath.Length = usKnownDllsPath.MaximumLength = 0;

        ntStatus = gsup.NtQuerySymbolicLinkObject(hLink, &usKnownDllsPath, &returnLength);
        if (ntStatus != STATUS_BUFFER_TOO_SMALL && ntStatus != STATUS_BUFFER_OVERFLOW)
        {
            break;
        }

        stringBuffer = (PWCH)heap_calloc(NULL, sizeof(UNICODE_NULL) + returnLength);
        if (stringBuffer == NULL) {
            break;
        }

        usKnownDllsPath.Buffer = stringBuffer;
        usKnownDllsPath.Length = 0;
        usKnownDllsPath.MaximumLength = (USHORT)returnLength;

        ntStatus = gsup.NtQuerySymbolicLinkObject(hLink, &usKnownDllsPath, &returnLength);
        if (!NT_SUCCESS(ntStatus)) {
            break;
        }

        cbPath = usKnownDllsPath.Length;

        if (IsWow64) {
            gsup.KnownDlls32Path = stringBuffer;
            gsup.KnownDlls32PathCbMax = cbPath;
        }
        else {
            gsup.KnownDllsPath = stringBuffer;
            gsup.KnownDllsPathCbMax = cbPath;
        }

        ctx = 0;

        do {

            returnLength = 0;
            ntStatus = gsup.NtQueryDirectoryObject(hDirectory, NULL, 0, TRUE, FALSE, &ctx, &returnLength);
            if (ntStatus != STATUS_BUFFER_TOO_SMALL)
                break;

            pDirInfo = (POBJECT_DIRECTORY_INFORMATION)heap_calloc(NULL, returnLength);
            if (pDirInfo == NULL)
                break;

            ntStatus = gsup.NtQueryDirectoryObject(hDirectory, pDirInfo, returnLength, TRUE, FALSE, &ctx, &returnLength);
            if (!NT_SUCCESS(ntStatus)) {
                heap_free(NULL, pDirInfo);
                break;
            }

            if (_wcsicmp(pDirInfo->TypeName.Buffer, L"Section") == 0) {

                dllEntry = (PSUP_PATH_ELEMENT_ENTRY)heap_calloc(NULL, sizeof(SUP_PATH_ELEMENT_ENTRY));
                if (dllEntry) {

                    cbNameEntry = (SIZE_T)pDirInfo->Name.MaximumLength;
                    dllEntry->Element = (PWSTR)heap_calloc(NULL, cbNameEntry);

                    if (dllEntry->Element) {

                        RtlCopyMemory(dllEntry->Element, pDirInfo->Name.Buffer, pDirInfo->Name.Length);
                        dllEntry->Next = dllsHead->Next;

                        // Remember max filename size.
                        if (cbNameEntry > cbMaxName) {
                            cbMaxName = cbNameEntry;
                        }

                        dllsHead->Next = dllEntry;
                    }
                    else {
                        heap_free(NULL, dllEntry);
                    }
                }
            }

            heap_free(NULL, pDirInfo);

        } while (TRUE);

        if (IsWow64) {
            gsup.KnownDlls32NameCbMax = cbMaxName;
        }
        else {
            gsup.KnownDllsNameCbMax = cbMaxName;
        }

        bResult = TRUE;

    } while (FALSE);

    if (hLink) {
        gsup.NtClose(hLink);
    }

    if (hDirectory) {
        gsup.NtClose(hDirectory);
    }

    if (!bResult && stringBuffer)
        heap_free(NULL, stringBuffer);

    return bResult;
}

/*
* load_apiset_namespace
*
* Purpose:
*
* Query apiset table from schema dll.
* Returns the ApiSet data pointer and optionally the HMODULE handle.
*
*/
PVOID load_apiset_namespace(
    _In_ LPCWSTR apiset_schema_dll,
    _Out_opt_ HMODULE* phModule,
    _Out_opt_ PSIZE_T pdata_size
)
{
    ULONG dataSize = 0, viewSize = 0;
    UINT i;
    HMODULE hApiSetDll;

    PIMAGE_NT_HEADERS ntHeaders;
    IMAGE_SECTION_HEADER* sectionTableEntry;
    PBYTE baseAddress;
    PBYTE dataPtr = NULL;

    MEMORY_BASIC_INFORMATION mbi;

#ifndef _WIN64
    PVOID oldValue;
#endif

    if (phModule) {
        *phModule = NULL;
    }
    if (pdata_size) {
        *pdata_size = 0;
    }

#ifndef _WIN64
    Wow64DisableWow64FsRedirection(&oldValue);
#endif
    hApiSetDll = LoadLibraryEx(apiset_schema_dll, NULL, LOAD_LIBRARY_AS_DATAFILE);
    if (hApiSetDll) {

        baseAddress = (PBYTE)(((ULONG_PTR)hApiSetDll) & ~3);

        ntHeaders = gsup.RtlImageNtHeader(baseAddress);

        if (VirtualQuery(baseAddress, &mbi, sizeof(mbi)) == sizeof(mbi)) {
            viewSize = (ULONG)mbi.RegionSize;   
        }

        __try {

            sectionTableEntry = IMAGE_FIRST_SECTION(ntHeaders);

            i = ntHeaders->FileHeader.NumberOfSections;
            while (i > 0) {
                if (_strnicmp((CHAR*)&sectionTableEntry->Name, API_SET_SECTION_NAME,
                    sizeof(API_SET_SECTION_NAME)) == 0)
                {
                    dataSize = sectionTableEntry->SizeOfRawData;

                    if (viewSize == 0 ||
                        sectionTableEntry->PointerToRawData >= viewSize ||
                        dataSize > viewSize - sectionTableEntry->PointerToRawData)
                    {
                        break;
                    }

                    dataPtr = (PBYTE)RtlOffsetToPointer(
                        baseAddress,
                        sectionTableEntry->PointerToRawData);

                    break;
                }
                i -= 1;
                sectionTableEntry += 1;
            }

        }
        __except (ex_filter(GetExceptionCode(), GetExceptionInformation()))
        {
            // Malformed file
            dataPtr = NULL;
        }

        // If we didn't find the section, free the module
        if (dataPtr == NULL) {
            FreeLibrary(hApiSetDll);
            hApiSetDll = NULL;
        }
        else {
            // Return the module handle if caller wants it
            if (phModule) {
                *phModule = hApiSetDll;
            }
            if (pdata_size) {
                *pdata_size = dataSize;
            }
        }
    }

#ifndef _WIN64
    Wow64RevertWow64FsRedirection(oldValue);
#endif

    return dataPtr;
}

/*
* unload_apiset_namespace
*
* Purpose:
*
* Unload a previously loaded ApiSet schema DLL.
*
*/
VOID unload_apiset_namespace(
    _In_ HMODULE hModule
)
{
    if (hModule != NULL) {
        FreeLibrary(hModule);
    }
}

/*
* validate_apiset_namespace
*
* Purpose:
* 
* Structural validation of an ApiSet namespace header against the actual
* per-schema layout (see apisetx.h). Reads only fixed header fields; never
* follows a namespace-internal offset pointer. Returns TRUE on success and
* fills *version / *count.
*
* On failure *error is set to:
*   WDEP_STATUS_404  map is NULL
*   WDEP_STATUS_208  unknown schema version
*   WDEP_STATUS_500  truncated / inconsistent header
*
* cb may be 0 (size unknown); in that case only the schema version and the
* presence of the required header fields are checked, and callers must rely
* on the SEH net for anything deeper.
*/
BOOL validate_apiset_namespace(
    _In_opt_ PVOID map,
    _In_ SIZE_T cb,
    _Out_ PULONG version,
    _Out_ PULONG count,
    _Out_ LPCWSTR* error
)
{
    ULONG v;

    *version = 0;
    *count = 0;
    *error = NULL;

    if (map == NULL) {
        *error = WDEP_STATUS_404;
        return FALSE;
    }

    // The base API_SET_NAMESPACE is just { ULONG Version; }. If cb is known
    // and too small even for that, nothing can be trusted.
    if (cb != 0 && cb < sizeof(API_SET_NAMESPACE)) {
        *error = WDEP_STATUS_500;
        return FALSE;
    }

    v = ((PAPI_SET_NAMESPACE)map)->Version;

    switch (v) {

    case API_SET_SCHEMA_VERSION_V2: {
        PAPI_SET_NAMESPACE_ARRAY_V2 ns = (PAPI_SET_NAMESPACE_ARRAY_V2)map;
        SIZE_T headerSize = FIELD_OFFSET(API_SET_NAMESPACE_ARRAY_V2, Array);

        if (cb != 0) {
            if (cb < headerSize) {
                *error = WDEP_STATUS_500;
                return FALSE;
            }
            if (ns->Count > (SIZE_T)-1 / sizeof(API_SET_NAMESPACE_ENTRY_V2) ||
                (SIZE_T)ns->Count * sizeof(API_SET_NAMESPACE_ENTRY_V2) > cb - headerSize)
            {
                *error = WDEP_STATUS_500;
                return FALSE;
            }
        }

        *version = v;
        *count = ns->Count;
        return TRUE;
    }

    case API_SET_SCHEMA_VERSION_V4: {
        PAPI_SET_NAMESPACE_ARRAY_V4 ns = (PAPI_SET_NAMESPACE_ARRAY_V4)map;
        SIZE_T headerSize = FIELD_OFFSET(API_SET_NAMESPACE_ARRAY_V4, Array);
        SIZE_T bound;

        if (cb != 0) {
            if (cb < headerSize) {
                *error = WDEP_STATUS_500;
                return FALSE;
            }
            // V4 carries an authoritative Size. It must be at least the
            // header and must fit in the mapping; use min(Size, cb).
            if (ns->Size < headerSize || (SIZE_T)ns->Size > cb) {
                *error = WDEP_STATUS_500;
                return FALSE;
            }
            bound = ns->Size;

            if (ns->Count > (SIZE_T)-1 / sizeof(API_SET_NAMESPACE_ENTRY_V4) ||
                (SIZE_T)ns->Count * sizeof(API_SET_NAMESPACE_ENTRY_V4)
                    > bound - headerSize)
            {
                *error = WDEP_STATUS_500;
                return FALSE;
            }
        }

        *version = v;
        *count = ns->Count;
        return TRUE;
    }

    case API_SET_SCHEMA_VERSION_V6: {
        PAPI_SET_NAMESPACE_V6 ns = (PAPI_SET_NAMESPACE_V6)map;
        SIZE_T headerSize = sizeof(API_SET_NAMESPACE_V6);
        SIZE_T bound;

        if (cb != 0) {
            if (cb < headerSize) {
                *error = WDEP_STATUS_500;
                return FALSE;
            }
            if (ns->Size < headerSize || (SIZE_T)ns->Size > cb) {
                *error = WDEP_STATUS_500;
                return FALSE;
            }
            bound = ns->Size;

            if (ns->Count > 0) {
                //
                // Namespace entries live at NamespaceEntryOffset, not inline.
                //
                if (ns->NamespaceEntryOffset < headerSize ||
                    (SIZE_T)ns->NamespaceEntryOffset > bound)
                {
                    *error = WDEP_STATUS_500;
                    return FALSE;
                }
                if (ns->Count > (SIZE_T)-1 / sizeof(API_SET_NAMESPACE_ENTRY_V6) ||
                    (SIZE_T)ns->Count * sizeof(API_SET_NAMESPACE_ENTRY_V6)
                        > bound - ns->NamespaceEntryOffset)
                {
                    *error = WDEP_STATUS_500;
                    return FALSE;
                }

                //
                // Hash table has Count entries of ULONG64 (see API_SET_HASH_ENTRY_V6 macro; sizeof(API_SET_HASH_ENTRY_V6) == sizeof(ULONG64)).
                //
                if (ns->NamespaceHashesOffset < headerSize ||
                    (SIZE_T)ns->NamespaceHashesOffset > bound)
                {
                    *error = WDEP_STATUS_500;
                    return FALSE;
                }
                if (ns->Count > (SIZE_T)-1 / sizeof(ULONG64) ||
                    (SIZE_T)ns->Count * sizeof(ULONG64) > bound - ns->NamespaceHashesOffset)
                {
                    *error = WDEP_STATUS_500;
                    return FALSE;
                }
            }
        }

        *version = v;
        *count = ns->Count;
        return TRUE;
    }

    default:
        //
        // Everything else including private V3 version is not handled.
        //
        *error = WDEP_STATUS_208;
        return FALSE;
    }
}

/*
* utils_init
*
* Purpose:
*
* Initialize support context structure.
*
*/
void utils_init()
{
    RtlSecureZeroMemory(&gsup, sizeof(SUP_CONTEXT));
    QueryPerformanceFrequency(&gsup.PerformanceFrequency);

    gsup.ApiSetMap = NtCurrentPeb()->ApiSetMap;
    if (gsup.ApiSetMap == NULL) {
        return;
    }

    HMODULE hNtdll = GetModuleHandle(L"ntdll.dll");
    if (hNtdll == NULL) {
        return;
    }

    gsup.NtOpenSymbolicLinkObject = (pfnNtOpenSymbolicLinkObject)GetProcAddress(hNtdll, "NtOpenSymbolicLinkObject");
    gsup.NtOpenDirectoryObject = (pfnNtOpenDirectoryObject)GetProcAddress(hNtdll, "NtOpenDirectoryObject");
    gsup.NtQueryDirectoryObject = (pfnNtQueryDirectoryObject)GetProcAddress(hNtdll, "NtQueryDirectoryObject");
    gsup.NtQuerySymbolicLinkObject = (pfnNtQuerySymbolicLinkObject)GetProcAddress(hNtdll, "NtQuerySymbolicLinkObject");
    gsup.RtlInitUnicodeString = (pfnRtlInitUnicodeString)GetProcAddress(hNtdll, "RtlInitUnicodeString");
    gsup.RtlCompareUnicodeStrings = (pfnRtlCompareUnicodeStrings)GetProcAddress(hNtdll, "RtlCompareUnicodeStrings");
    gsup.RtlCompareUnicodeString = (pfnRtlCompareUnicodeString)GetProcAddress(hNtdll, "RtlCompareUnicodeString");
    gsup.RtlImageNtHeader = (pfnRtlImageNtHeader)GetProcAddress(hNtdll, "RtlImageNtHeader");
    gsup.NtClose = (pfnNtClose)GetProcAddress(hNtdll, "NtClose");

    if (gsup.NtOpenSymbolicLinkObject == NULL ||
        gsup.NtOpenDirectoryObject == NULL ||
        gsup.NtQueryDirectoryObject == NULL ||
        gsup.NtQuerySymbolicLinkObject == NULL ||
        gsup.RtlInitUnicodeString == NULL ||
        gsup.RtlCompareUnicodeStrings == NULL ||
        gsup.RtlCompareUnicodeString == NULL ||
        gsup.RtlImageNtHeader == NULL ||
        gsup.NtClose == NULL)
    {
        return;
    }

    BOOL bWow64 = FALSE;
    gsup.dwAllocationGranularity = PAGE_GRANULARITY;

    if (IsWow64Process(GetCurrentProcess(), &bWow64)) {

        SYSTEM_INFO si;

        if (bWow64) {
            GetNativeSystemInfo(&si);
        }
        else {
            GetSystemInfo(&si);
        }

        gsup.dwAllocationGranularity = si.dwAllocationGranularity;

    }

    if (build_knowndlls_list(FALSE) &&
        build_knowndlls_list(TRUE))
    {
        gsup.Initialized = TRUE;
    }

}

_Success_(return != FALSE)
BOOL checked_add_size(
    _In_ SIZE_T a,
    _In_ SIZE_T b,
    _Out_ SIZE_T* result
)
{
    if (result == NULL || a > ((SIZE_T)-1) - b)
        return FALSE;

    *result = a + b;

    return TRUE;
}

_Success_(return != FALSE)
BOOL checked_mul_add_size(
    _In_ SIZE_T value,
    _In_ SIZE_T multiplier,
    _In_ SIZE_T extra,
    _Out_ SIZE_T* result
)
{
    SIZE_T product;

    if (result == NULL ||
        (multiplier != 0 && value > ((SIZE_T)-1) / multiplier))
    {
        return FALSE;
    }

    product = value * multiplier;

    return checked_add_size(product, extra, result);
}

/*
* resolve_apiset_name
*
* Purpose:
*
* Lookup apiset target dll by contract name.
*
*/
_Success_(return != NULL)
LPWSTR resolve_apiset_name(
    _In_ LPCWSTR apiset_name,
    _In_opt_ LPCWSTR parent_name,
    _Out_ SIZE_T * name_length,
    _Out_opt_ LPWSTR * resolved_contract_name,
    _Out_opt_ SIZE_T * resolved_contract_length
)
{
    BOOL success = FALSE;

    NTSTATUS status = STATUS_NOT_FOUND;
    ULONG namespace_version = 0;

    SIZE_T name_buffer_size = 0, contract_buffer_size = 0;
    SIZE_T resolved_name_chars = 0, contract_name_chars = 0;

    PAPI_SET_NAMESPACE api_set_namespace = NULL;

    LPWSTR resolved_name_buffer = NULL, contract_name_buffer = NULL;
    LPWSTR result = NULL;

    UNICODE_STRING name_us, parent_name_us, resolved_name_us, contract_name_us;

    if (name_length == NULL)
        return NULL;

    __try {

        //
        // Initialize output parameters.
        //
        *name_length = 0;

        if (resolved_contract_name)
            *resolved_contract_name = NULL;

        if (resolved_contract_length)
            *resolved_contract_length = 0;

        do {

            //
            // Validate initialization state.
            //
            if (!apiset_name ||
                !gsup.Initialized ||
                !gsup.ApiSetMap ||
                !gsup.RtlInitUnicodeString)
            {
                break;
            }

            api_set_namespace = (PAPI_SET_NAMESPACE)gsup.ApiSetMap;
            namespace_version = api_set_namespace->Version;

            //
            // Initialize input strings.
            //
            RtlInitEmptyUnicodeString(&parent_name_us, NULL, 0);
            gsup.RtlInitUnicodeString(&name_us, apiset_name);
            if (parent_name) {
                gsup.RtlInitUnicodeString(&parent_name_us, parent_name);
            }

            //
            // Initialize output strings.
            //
            RtlInitEmptyUnicodeString(&resolved_name_us, NULL, 0);
            RtlInitEmptyUnicodeString(&contract_name_us, NULL, 0);

            //
            // Resolve the API set according to the namespace version.
            //
            switch (namespace_version) {

            case API_SET_SCHEMA_VERSION_V2:

                status = ApiSetResolveToHostV2(
                    api_set_namespace,
                    &name_us,
                    (parent_name != NULL) ? &parent_name_us : NULL,
                    &resolved_name_us);

                break;

            case API_SET_SCHEMA_VERSION_V4:

                status = ApiSetResolveToHostV4(
                    api_set_namespace,
                    &name_us,
                    (parent_name != NULL) ? &parent_name_us : NULL,
                    &resolved_name_us);

                break;

            case API_SET_SCHEMA_VERSION_V6:

                status = ApiSetResolveToHostV6(
                    api_set_namespace,
                    &name_us,
                    (parent_name != NULL) ? &parent_name_us : NULL,
                    &resolved_name_us);

                break;

            default:
                break;
            }

            //
            // Handle an unversioned API set stem.
            //
            if (!NT_SUCCESS(status) &&
                namespace_version == API_SET_SCHEMA_VERSION_V6)
            {
                status = ApiSetpExpandApiSetStemV6(
                    api_set_namespace,
                    &name_us,
                    (parent_name != NULL) ? &parent_name_us : NULL,
                    &contract_name_us,
                    &resolved_name_us);
            }

            //
            // Validate the resolved host name.
            //
            if (!NT_SUCCESS(status) ||
                resolved_name_us.Buffer == NULL ||
                resolved_name_us.Length == 0 ||
                (resolved_name_us.Length % sizeof(WCHAR)) != 0)
            {
                break;
            }

            resolved_name_chars = resolved_name_us.Length / sizeof(WCHAR);

            //
            // Allocate and copy the resolved host name.
            //
            if (!checked_add_size(
                resolved_name_us.Length,
                sizeof(WCHAR),
                &name_buffer_size))
            {
                break;
            }

            resolved_name_buffer = (LPWSTR)heap_calloc(NULL, name_buffer_size);
            if (resolved_name_buffer == NULL)
                break;

            RtlCopyMemory(resolved_name_buffer,
                resolved_name_us.Buffer,
                resolved_name_us.Length);

            resolved_name_buffer[resolved_name_chars] = UNICODE_NULL;

            //
            // Copy the expanded contract name when requested.
            //
            // Contract allocation failure is NOT fatal: the host name
            // remains valid and is returned without a contract. On any
            // contract failure contract_name_buffer stays NULL and the
            // caller receives NULL / 0 for the contract out-params.
            //
            if (resolved_contract_name && contract_name_us.Length) {

                if (contract_name_us.Buffer != NULL &&
                    (contract_name_us.Length % sizeof(WCHAR)) == 0)
                {
                    contract_name_chars = contract_name_us.Length / sizeof(WCHAR);

                    if (checked_add_size(contract_name_us.Length,
                        sizeof(WCHAR),
                        &contract_buffer_size))
                    {
                        contract_name_buffer = (LPWSTR)heap_calloc(NULL, contract_buffer_size);
                        if (contract_name_buffer != NULL) {

                            RtlCopyMemory(contract_name_buffer,
                                contract_name_us.Buffer,
                                contract_name_us.Length);

                            contract_name_buffer[contract_name_chars] = UNICODE_NULL;
                        }
                    }
                }
            }

            //
            // Publish output lengths after all required allocations
            // and copies have completed successfully.
            //
            *name_length = resolved_name_chars;

            if (resolved_contract_name && contract_name_buffer != NULL) {

                if (resolved_contract_length) {
                    *resolved_contract_length = contract_name_chars;
                }

                *resolved_contract_name = contract_name_buffer;
                contract_name_buffer = NULL;
            }

            result = resolved_name_buffer;
            resolved_name_buffer = NULL;

            success = TRUE;

        } while (FALSE);

    }
    __except (ex_filter(
        GetExceptionCode(),
        GetExceptionInformation()))
    {
        success = FALSE;
    }

    //
    // Cleanup.
    //
    if (resolved_name_buffer) {
        heap_free(NULL, resolved_name_buffer);
    }

    if (contract_name_buffer) {
        heap_free(NULL, contract_name_buffer);
    }

    return success ? result : NULL;
}

/*
* get_manifest_base64
*
* Purpose:
*
* Read SxS create process manifest from the file resource and return it as base64 encoded array.
*
*/
LPVOID get_manifest_base64(
    _In_ HMODULE module
)
{
    HRSRC   h_manifest;
    DWORD   sz_manifest, cch_encoded = 0;
    HGLOBAL p_manifest;
    LPVOID  encoded;
    size_t  buffer_size = 0;

    if (module == NULL) {
        return NULL;
    }

    do {
        h_manifest = FindResource(module, CREATEPROCESS_MANIFEST_RESOURCE_ID, RT_MANIFEST);
        if (h_manifest == NULL) {
            DEBUG_PRINT_LASTERROR("get_manifest: FindResource");
            break;
        }

        sz_manifest = SizeofResource(module, h_manifest);
        if (sz_manifest == 0) {
            DEBUG_PRINT_LASTERROR("get_manifest: SizeofResource");
            break;
        }

        p_manifest = LoadResource(module, h_manifest);
        if (p_manifest == NULL) {
            DEBUG_PRINT_LASTERROR("get_manifest: LoadResource");
            break;
        }

        if (!CryptBinaryToString(p_manifest, sz_manifest,
            CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
            NULL,
            &cch_encoded))
        {
            DEBUG_PRINT_LASTERROR("get_manifest: CryptBinaryToString (1)");
            break;
        }

        if (FAILED(SizeTMult(cch_encoded, sizeof(WCHAR), &buffer_size))) {
            DEBUG_PRINT_SIMPLE("get_manifest: arithmetic overflow");
            break;
        }

        encoded = heap_calloc(NULL, buffer_size);
        if (encoded) {
            if (CryptBinaryToString(p_manifest, sz_manifest,
                CRYPT_STRING_BASE64 | CRYPT_STRING_NOCRLF,
                encoded, &cch_encoded))
            {
                return encoded;
            }
            else {
                DEBUG_PRINT_LASTERROR("get_manifest: CryptBinaryToString (2)");
                heap_free(NULL, encoded);
            }
        }

    } while (FALSE);

    return NULL;
}

/*
* get_params_token
*
* Purpose:
*
* Query tokens from parameters string.
*
*/
/*
* get_params_token
*
* Purpose:
*
* Query tokens from parameters string.
*
*/
_Success_(return) 
BOOL get_params_token(
    _In_ LPCWSTR params,
    _In_ ULONG token_index,
    _Out_ LPWSTR buffer,
    _In_ ULONG buffer_length,
    _Out_ PULONG token_len
)
{
    ULONG c, plen = 0;
    WCHAR divider;
    BOOL overflow = FALSE;

    *token_len = 0;

    if (params == NULL) {
        if ((buffer != NULL) && (buffer_length > 0)) {
            *buffer = 0;
        }
        return FALSE;
    }

    for (c = 0; c <= token_index; c++) {
        plen = 0;

        while (*params == ' ') {
            params++;
        }

        switch (*params) {
        case 0:
            goto zero_term_exit;

        case '"':
            params++;
            divider = '"';
            break;

        default:
            divider = ' ';
        }

        while ((*params != '"') && (*params != divider) && (*params != 0)) {
            plen++;
            if (c == token_index) {
                if (plen < buffer_length) {
                    if (buffer != NULL) {
                        *buffer = *params;
                        buffer++;
                    }
                }
                else {
                    overflow = TRUE;
                }
            }
            params++;
        }

        if (*params != 0)
            params++;
    }

zero_term_exit:

    if ((buffer != NULL) && (buffer_length > 0))
        *buffer = 0;

    *token_len = plen;

    return (plen < buffer_length && !overflow) ? TRUE : FALSE;
}

/*
* get_params_option
*
* Purpose:
*
* Query parameters options by name and type.
*
*/
_Success_(return) 
BOOL get_params_option(
    _In_ LPCWSTR params,
    _In_ LPCWSTR option_name,
    _In_ BOOL is_parametric,
    _Out_opt_ LPWSTR value,
    _In_ ULONG value_length, //in chars
    _Out_opt_ PULONG param_length
)
{
    BOOL result;
    WCHAR param_buffer[MAX_PATH + 1];
    ULONG rlen;
    INT	i = 0;

    if (param_length)
        *param_length = 0;

    if (is_parametric) {
        if (value == NULL || value_length == 0)
        {
            return FALSE;
        }
    }

    if (value)
        *value = L'\0';

    RtlSecureZeroMemory(param_buffer, sizeof(param_buffer));

    while (get_params_token(
        params,
        i,
        param_buffer,
        MAX_PATH,
        &rlen))
    {
        if (rlen == 0)
            break;

        if (wcscmp(param_buffer, option_name) == 0) {
            if (is_parametric) {
                result = get_params_token(params, i + 1, value, value_length, &rlen);
                if (param_length)
                    *param_length = rlen;
                return result;
            }

            return TRUE;
        }
        ++i;
    }

    return FALSE;
}

/*
* next_command_line_token
*
* Purpose:
*
* Query next token from the command line.
*
*/
BOOL next_command_line_token(
    _Inout_ LPCWSTR* cursor,
    _Out_ LPCWSTR* tokenStart,
    _Out_ PSIZE_T tokenLength)
{
    LPCWSTR current;

    current = *cursor;
    while (*current == L' ' || *current == L'\t')
        ++current;

    if (*current == L'\0')
    {
        *cursor = current;
        *tokenStart = current;
        *tokenLength = 0;
        return FALSE;
    }

    if (*current == L'"')
    {
        *tokenStart = ++current;
        while (*current != L'\0' && *current != L'"')
            ++current;

        *tokenLength = (SIZE_T)(current - *tokenStart);
        if (*current == L'"')
            ++current;
    }
    else
    {
        *tokenStart = current;
        while (*current != L'\0' &&
            *current != L' ' && *current != L'\t')
        {
            ++current;
        }

        *tokenLength = (SIZE_T)(current - *tokenStart);
    }

    *cursor = current;
    return TRUE;
}

/*
* report_exception_to_client
*
* Purpose:
*
* Send exception information to the client.
*
*/
VOID report_exception_to_client(
    _In_ SOCKET s,
    _In_ exception_location location,
    _In_ DWORD exception_code
)
{
    WCHAR text[200];

    StringCchPrintf(text, ARRAYSIZE(text),
        L"%s{\"code\":%lu,"
        L"\"location\":%lu}\r\n",
        WDEP_STATUS_600,
        exception_code,
        (ULONG)location);

    sendstring_plaintext_no_track(s, text);
}

/*
* ansi_to_wide_copy
*
* Purpose:
*
* Copies a NUL-terminated ANSI (assumed 8-bit) string to a wide string buffer
* performing a simple zero-extended widening (no codepage conversion).
*
*/
SIZE_T ansi_to_wide_copy(
    _In_z_ const char* src,
    _Out_writes_(dest_cch) _Post_z_ WCHAR * dest,
    _In_ SIZE_T dest_cch
)
{
    if (!src || !dest || dest_cch == 0)
        return 0;

    SIZE_T i = 0;
    while (i < dest_cch - 1 && src[i] != '\0') {
        dest[i] = (WCHAR)(unsigned char)src[i];
        i++;
    }

    if (i < dest_cch) {
        dest[i] = L'\0';
    }
    return (src[i] == '\0') ? i : 0;
}

/*
* json_escape_string
*
* Purpose:
*
* Escape JSON special characters.
*
*/
_Success_(return)
BOOL json_escape_string(
    _In_z_ LPCWSTR src,
    _Out_writes_to_(dest_cch, *out_len) _Post_z_ LPWSTR dest,
    _In_ SIZE_T dest_cch,
    _Out_opt_ SIZE_T * out_len
)
{
    SIZE_T used = 0;
    WCHAR ch;

    if (out_len) *out_len = 0;
    if (dest_cch == 0) return FALSE;

    while ((ch = *src++) != 0) {
        switch (ch) {
        case L'\"':
        case L'\\':
            if (used + 2 >= dest_cch) return FALSE;
            dest[used++] = L'\\';
            dest[used++] = ch;
            break;
        case L'\b':
            if (used + 2 >= dest_cch) return FALSE;
            dest[used++] = L'\\';
            dest[used++] = L'b';
            break;
        case L'\f':
            if (used + 2 >= dest_cch) return FALSE;
            dest[used++] = L'\\';
            dest[used++] = L'f';
            break;
        case L'\n':
            if (used + 2 >= dest_cch) return FALSE;
            dest[used++] = L'\\';
            dest[used++] = L'n';
            break;
        case L'\r':
            if (used + 2 >= dest_cch) return FALSE;
            dest[used++] = L'\\';
            dest[used++] = L'r';
            break;
        case L'\t':
            if (used + 2 >= dest_cch) return FALSE;
            dest[used++] = L'\\';
            dest[used++] = L't';
            break;
        default:
            if (ch < 0x20) {
                if (used + 6 >= dest_cch) return FALSE;
                dest[used++] = L'\\';
                dest[used++] = L'u';
                dest[used++] = L'0';
                dest[used++] = L'0';
                dest[used++] = L"0123456789ABCDEF"[(ch >> 4) & 0xF];
                dest[used++] = L"0123456789ABCDEF"[ch & 0xF];
            }
            else {
                if (used + 1 >= dest_cch) return FALSE;
                dest[used++] = ch;
            }
            break;
        }
    }

    if (used >= dest_cch) return FALSE;
    dest[used] = 0;
    if (out_len) *out_len = used;
    return TRUE;
}

/*
* select_server_port
*
* Purpose:
*
* Parse server port from command line or return default.
*
*/
BOOL select_server_port(
    _Out_ u_short* serverPort
)
{
    LPCWSTR commandLine;
    LPCWSTR tokenStart;
    LPCWSTR valueStart;
    SIZE_T tokenLength, valueLength;
    SIZE_T i;
    ULONG port;
    ULONG digit;

    if (!serverPort)
        return FALSE;

    *serverPort = APP_PORT_DEFAULT;
    commandLine = GetCommandLineW();

    while (next_command_line_token(&commandLine, &tokenStart, &tokenLength)) {
        if (tokenLength != 4 ||
            wcsncmp(tokenStart, L"port", tokenLength) != 0)
        {
            continue;
        }

        // A present option with no value is invalid, not the default.
        if (!next_command_line_token(&commandLine,
            &valueStart, &valueLength) || valueLength == 0)
        {
            return FALSE;
        }

        port = 0;
        for (i = 0; i < valueLength; ++i) {
            if (valueStart[i] < L'0' || valueStart[i] > L'9')
                return FALSE;

            digit = (ULONG)(valueStart[i] - L'0');
            if (port > (65535u - digit) / 10u)
                return FALSE;

            port = port * 10u + digit;
        }

        // Port zero requests an OS-assigned ephemeral port, which this
        // server does not support because clients expect a fixed port.
        if (port == 0)
            return FALSE;

        *serverPort = (u_short)port;
        return TRUE;
    }

    return TRUE;
}
