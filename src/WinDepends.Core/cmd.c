/*
*  File: cmd.c
*
*  Created on: Aug 30, 2024
*
*  Modified on: Dec 25, 2026
*
*      Project: WinDepends.Core
*
*      Author: WinDepends dev team
*/

#include "global.h"

typedef struct {
    wchar_t* cmd;
    cmd_entry_type type;
} cmd_entry, * pcmd_entry;

// Command line array sorted for binary search.
static const cmd_entry cmds[] = {
    { L"apisetmapsrc",   ce_apisetmapsrc },
    { L"apisetnsinfo",   ce_apisetnsinfo },
    { L"apisetresolve",  ce_apisetresolve },
    { L"callstats",      ce_callstats },
    { L"close",          ce_close },
    { L"exit",           ce_exit },
    { L"exports",        ce_exports },
    { L"headers",        ce_headers },
    { L"imports",        ce_imports },
    { L"knowndlls",      ce_knowndlls },
    { L"open",           ce_open },
    { L"shutdown",       ce_shutdown }
};

/*
* get_command_entry
*
* Purpose:
*
* Returns the corresponding cmd_entry_type if found.
*
*/
cmd_entry_type get_command_entry(
    _In_ LPCWSTR cmd
)
{
    int left = 0, right = ARRAYSIZE(cmds) - 1;
    int mid, cmp;

    while (left <= right) {
        mid = left + (right - left) / 2;
        cmp = wcscmp(cmds[mid].cmd, cmd);
        if (cmp == 0)
            return cmds[mid].type;
        if (cmp < 0)
            left = mid + 1;
        else
            right = mid - 1;
    }
    return ce_unknown;
}

/*
* cmd_unknown_command
*
* Purpose:
*
* Unknown command handler.
*
*/
void cmd_unknown_command(
    _In_ SOCKET s
)
{
    sendstring_plaintext_no_track(s, WDEP_STATUS_405);
}

/*
* cmd_callstats
*
* Purpose:
*
* Server call stats.
*
*/
void cmd_callstats(
    _In_ SOCKET s,
    _In_opt_ pmodule_ctx context
)
{
    WCHAR buffer[512];
    DWORD64 totalBytesSent = 0, totalSendCalls = 0, totalTimeSpent = 0;

    if (context == NULL) {
        sendstring_plaintext_no_track(s, WDEP_STATUS_501);
        return;
    }

    __try {

        if (context->enable_call_stats) {

            totalBytesSent = context->total_bytes_sent;
            totalSendCalls = context->total_send_calls;
            totalTimeSpent = context->total_time_spent;

        }

    }
    __finally
    {
        StringCchPrintf(buffer, ARRAYSIZE(buffer),
            L"%s{\"totalBytesSent\":%llu,"
            L"\"totalSendCalls\":%llu,"
            L"\"totalTimeSpent\":%llu}\r\n",
            WDEP_STATUS_OK,
            totalBytesSent,
            totalSendCalls,
            totalTimeSpent);

        sendstring_plaintext_no_track(s, buffer);
    }
}

/*
* cmd_query_knowndlls_list
*
* Purpose:
*
* Return KnownDlls list.
*
*/
void cmd_query_knowndlls_list(
    _In_ SOCKET s,
    _In_opt_ LPCWSTR params
)
{
    BOOL is_wow64, send_ok, response_ok;
    LIST_ENTRY msg_lh;
    PSUP_PATH_ELEMENT_ENTRY dlls_head, dll_entry;
    PWSTR dlls_path;
    PWCH buffer;
    SIZE_T sz, i;
    HRESULT hr;
    PWSTR endPtr;
    SIZE_T remaining, len;
    WCHAR escapedName[1024];
    PWSTR escapedPath;
    SIZE_T pathLen, escPathLen, escPathAlloc;

    if (params == NULL || !gsup.Initialized) {
        sendstring_plaintext_no_track(s, WDEP_STATUS_500);
        return;
    }

    is_wow64 = (wcsncmp(params, L"32", 2) == 0);

    if (is_wow64) {
        dlls_head = &gsup.KnownDlls32Head;
        dlls_path = gsup.KnownDlls32Path;
        sz = (MAX_PATH * sizeof(WCHAR)) + gsup.KnownDlls32NameCbMax + gsup.KnownDlls32PathCbMax;
    }
    else {
        dlls_head = &gsup.KnownDllsHead;
        dlls_path = gsup.KnownDllsPath;
        sz = (MAX_PATH * sizeof(WCHAR)) + gsup.KnownDllsNameCbMax + gsup.KnownDllsPathCbMax;
    }

    if (sz == 0 || dlls_path == NULL) {
        sendstring_plaintext_no_track(s, WDEP_STATUS_500);
        return;
    }

    pathLen = wcslen(dlls_path);
    escPathAlloc = (pathLen * 6) + 1;
    escapedPath = (PWSTR)heap_calloc(NULL, escPathAlloc * sizeof(WCHAR));
    if (escapedPath == NULL) {
        sendstring_plaintext_no_track(s, WDEP_STATUS_500);
        return;
    }

    if (!json_escape_string(dlls_path, escapedPath, escPathAlloc, &escPathLen)) {
        heap_free(NULL, escapedPath);
        sendstring_plaintext_no_track(s, WDEP_STATUS_500);
        return;
    }

    buffer = (PWCH)heap_calloc(NULL, sz);
    if (buffer == NULL) {
        heap_free(NULL, escapedPath);
        sendstring_plaintext_no_track(s, WDEP_STATUS_500);
        return;
    }

    InitializeListHead(&msg_lh);
    response_ok = FALSE;

    hr = StringCchPrintfEx(buffer,
        sz / sizeof(WCHAR),
        &endPtr,
        (size_t*)&remaining,
        0,
        L"%ws{\"path\":\"%ws\", \"entries\":[",
        WDEP_STATUS_OK,
        escapedPath);

    if (SUCCEEDED(hr)) {
        response_ok = mlist_add(&msg_lh, buffer, endPtr - buffer);
    }

    if (response_ok) {
        i = 0;
        dll_entry = dlls_head->Next;

        while (dll_entry && response_ok) {

            if (i > 0) {
                if (!mlist_add(&msg_lh, JSON_COMMA, JSON_COMMA_LEN)) {
                    response_ok = FALSE;
                    break;
                }
            }

            if (!json_escape_string(dll_entry->Element, escapedName, ARRAYSIZE(escapedName), &len)) {
                escapedName[0] = 0;
                len = 0;
            }

            hr = StringCchPrintfEx(
                buffer,
                sz / sizeof(WCHAR),
                &endPtr,
                (size_t*)&remaining,
                0,
                L"\"%ws\"",
                escapedName
            );

            if (SUCCEEDED(hr)) {
                if (!mlist_add(&msg_lh, buffer, endPtr - buffer)) {
                    response_ok = FALSE;
                    break;
                }
            }
            else {
                response_ok = FALSE;
                break;
            }

            dll_entry = dll_entry->Next;
            ++i;
        }

        if (response_ok) {
            if (!mlist_add(&msg_lh, L"]}\r\n", WSTRING_LEN(L"]}\r\n"))) {
                response_ok = FALSE;
            }
        }
    }

    if (!response_ok) {
        mlist_traverse(&msg_lh, mlist_free, s, NULL);
        sendstring_plaintext_no_track(s, WDEP_STATUS_500);
    }
    else {
        send_ok = mlist_traverse(&msg_lh, mlist_send, s, NULL);
        if (!send_ok) {
            sendstring_plaintext_no_track(s, WDEP_STATUS_500);
        }
    }

    heap_free(NULL, buffer);
    heap_free(NULL, escapedPath);
}

/*
* apiset_map_region_size
*
* Purpose:
*
* Best-effort upper bound on the bytes available at an ApiSet map pointer.
*
*/
SIZE_T apiset_map_region_size(
    _In_opt_ PVOID map
)
{
    MEMORY_BASIC_INFORMATION mbi;
    PBYTE end, p;

    if (map == NULL) {
        return 0;
    }

    if (VirtualQuery(map, &mbi, sizeof(mbi)) == sizeof(mbi)) {
        p = (PBYTE)map;
        end = (PBYTE)mbi.BaseAddress + mbi.RegionSize;
        if (end > p) {
            return (SIZE_T)(end - p);
        }
    }
    return 0;
}

/*
* cmd_apisetnamespace_info
*
* Purpose:
*
* Retrieve apiset namespace information.
* If params is provided, loads namespace from specified file temporarily for query.
* If params is NULL, uses current gsup.ApiSetMap.
*
*/
void cmd_apisetnamespace_info(
    _In_ SOCKET s,
    _In_opt_ LPCWSTR params
)
{
    BOOL bTempLoad = FALSE, bError = FALSE;
    ULONG version = 0, count = 0, param_length;
    SIZE_T sz, mapSize = 0;
    LPCWSTR ErrorCode = NULL;
    PVOID TempApiSetMap = NULL;
    PWCH file_name = NULL;
    PAPI_SET_NAMESPACE ApiSetNamespace = NULL;
    HMODULE hTempModule = NULL;
    WCHAR buffer[200];

    if (gsup.Initialized == FALSE) {
        sendstring_plaintext_no_track(s, WDEP_STATUS_500);
        return;
    }

    __try {

        __try {

            if (params != NULL) {
                sz = (wcslen(params) + 1) * sizeof(WCHAR);
                file_name = (PWCH)heap_calloc(NULL, sz);
                if (file_name != NULL) {
                    param_length = 0;
                    if (get_params_option(
                        params,
                        L"file",
                        TRUE,
                        file_name,
                        (ULONG)(sz / sizeof(WCHAR)),
                        &param_length))
                    {
                        TempApiSetMap = load_apiset_namespace(
                            file_name, &hTempModule, &mapSize);
                        if (TempApiSetMap) {
                            bTempLoad = TRUE;
                            ApiSetNamespace = (PAPI_SET_NAMESPACE)TempApiSetMap;
                        }
                        else {
                            ErrorCode = WDEP_STATUS_404;
                            bError = TRUE;
                            __leave;
                        }
                    }
                }
            }

            if (!bTempLoad) {
                ApiSetNamespace = (PAPI_SET_NAMESPACE)gsup.ApiSetMap;
                mapSize = gsup.ApiSetMapSize;
                if (mapSize == 0) {
                    mapSize = apiset_map_region_size(gsup.ApiSetMap);
                }
            }

            if (!validate_apiset_namespace(
                ApiSetNamespace,
                mapSize,
                &version,
                &count,
                &ErrorCode))
            {
                bError = TRUE;
                __leave;
            }

        }
        __except (ex_filter(GetExceptionCode(), GetExceptionInformation())) {
            bError = TRUE;
            ErrorCode = WDEP_STATUS_500;
        }
    }
    __finally {

        if (bTempLoad && hTempModule != NULL) {
            unload_apiset_namespace(hTempModule);
        }

        if (file_name != NULL) {
            heap_free(NULL, file_name);
        }

        if (bError) {
            sendstring_plaintext_no_track(s, ErrorCode);
        }
        else {
            buffer[0] = 0;
            StringCchPrintf(buffer, ARRAYSIZE(buffer),
                L"%ws{\"version\":%u, \"count\":%lu}\r\n",
                WDEP_STATUS_OK,
                version, count);
            sendstring_plaintext_no_track(s, buffer);
        }
    }
}

/*
* cmd_set_apisetmap_src
*
* Purpose:
*
* Change apiset namespace source.
*
*/
void cmd_set_apisetmap_src(
    _In_ SOCKET s,
    _In_opt_ LPCWSTR params
)
{
    BOOL bResult = FALSE;
    ULONG param_length;
    SIZE_T sz, newMapSize = 0;
    PWCH file_name = NULL;
    PVOID api_set_namespace;
    HMODULE hModule = NULL;

    if (!gsup.Initialized) {
        sendstring_plaintext_no_track(s, WDEP_STATUS_500);
        return;
    }

    if (params == NULL) {
        // Unload any previously loaded custom ApiSet
        if (gsup.UseApiSetMapFile && gsup.ApiSetMapModule != NULL) {
            unload_apiset_namespace(gsup.ApiSetMapModule);
            gsup.ApiSetMapModule = NULL;
        }

        gsup.UseApiSetMapFile = FALSE;
        gsup.ApiSetMap = NtCurrentPeb()->ApiSetMap;
        gsup.ApiSetMapSize = apiset_map_region_size(gsup.ApiSetMap);
        sendstring_plaintext_no_track(s, WDEP_STATUS_OK);
    }
    else {
        sz = (wcslen(params) + 1) * sizeof(WCHAR);
        file_name = (PWCH)heap_calloc(NULL, sz);
        if (file_name != NULL) {

            param_length = 0;
            if (get_params_option(
                params,
                L"file",
                TRUE,
                file_name,
                (ULONG)(sz / sizeof(WCHAR)),
                &param_length))
            {
                api_set_namespace = load_apiset_namespace(file_name, &hModule, &newMapSize);
                if (api_set_namespace) {
                    // Unload previous custom ApiSet if any
                    if (gsup.UseApiSetMapFile && gsup.ApiSetMapModule != NULL) {
                        unload_apiset_namespace(gsup.ApiSetMapModule);
                    }

                    gsup.UseApiSetMapFile = TRUE;
                    gsup.ApiSetMap = api_set_namespace;
                    gsup.ApiSetMapSize = newMapSize;
                    gsup.ApiSetMapModule = hModule;
                    bResult = TRUE;
                }
            }

            heap_free(NULL, file_name);
            sendstring_plaintext_no_track(s, bResult ? WDEP_STATUS_OK : WDEP_STATUS_500);
        }
        else {
            sendstring_plaintext_no_track(s, WDEP_STATUS_500);
        }
    }
}

/*
* cmd_resolve_apiset_name
*
* Purpose:
*
* Resolve apiset library name.
*
*/
void cmd_resolve_apiset_name(
    _In_ SOCKET s,
    _In_ LPCWSTR api_set_name,
    _In_ pmodule_ctx context
)
{
    BOOL has_contract = FALSE, sent = FALSE;

    SIZE_T name_length = 0, contract_length = 0;
    SIZE_T escaped_name_capacity = 0, escaped_contract_capacity = 0;
    SIZE_T escaped_name_bytes = 0, escaped_contract_bytes = 0;
    SIZE_T escaped_name_length = 0, escaped_contract_length = 0;
    SIZE_T response_chars = 0, response_bytes = 0;

    LPWSTR resolved_name = NULL, resolved_contract = NULL;
    LPWSTR escaped_name = NULL, escaped_contract = NULL;
    LPWSTR buffer = NULL;

    do {

        //
        // Resolve the API set.
        //
        resolved_name = resolve_apiset_name(api_set_name,
            NULL,
            &name_length,
            &resolved_contract,
            &contract_length);

        if (resolved_name == NULL || name_length == 0)
            break;

        if ((resolved_contract == NULL) != (contract_length == 0))
            break;

        has_contract = (resolved_contract != NULL);

        //
        // Calculate the maximum escaped host name buffer size.
        //
        if (!checked_mul_add_size(name_length,
            6,
            1,
            &escaped_name_capacity))
        {
            break;
        }

        if (!checked_mul_add_size(escaped_name_capacity,
            sizeof(WCHAR),
            0,
            &escaped_name_bytes))
        {
            break;
        }

        escaped_name = (LPWSTR)heap_calloc(NULL, escaped_name_bytes);
        if (escaped_name == NULL)
            break;

        //
        // Escape the resolved host name.
        //
        if (!json_escape_string(resolved_name,
            escaped_name,
            escaped_name_capacity,
            &escaped_name_length))
        {
            break;
        }

        //
        // Escape the contract name when present.
        //
        if (has_contract) {

            if (!checked_mul_add_size(contract_length,
                6,
                1,
                &escaped_contract_capacity))
            {
                break;
            }

            if (!checked_mul_add_size(escaped_contract_capacity,
                sizeof(WCHAR),
                0,
                &escaped_contract_bytes))
            {
                break;
            }

            escaped_contract = (LPWSTR)heap_calloc(NULL, escaped_contract_bytes);
            if (escaped_contract == NULL)
                break;

            if (!json_escape_string(resolved_contract,
                escaped_contract,
                escaped_contract_capacity,
                &escaped_contract_length))
            {
                break;
            }
        }

        //
        // Calculate the final response buffer size.
        //
        response_chars = MAX_PATH;

        if (!checked_add_size(response_chars,
            escaped_name_capacity,
            &response_chars))
        {
            break;
        }

        if (has_contract) {

            if (!checked_add_size(response_chars,
                escaped_contract_capacity,
                &response_chars))
            {
                break;
            }
        }

        if (!checked_mul_add_size(response_chars,
            sizeof(WCHAR),
            0,
            &response_bytes))
        {
            break;
        }

        buffer = (LPWSTR)heap_calloc(NULL, response_bytes);
        if (buffer == NULL)
            break;

        //
        // Format and send the response.
        //
        if (has_contract) {

            if (SUCCEEDED(StringCchPrintf(buffer,
                response_chars,
                L"%ws{\"path\":\"%ws\",\"contract\":\"%ws\"}\r\n",
                WDEP_STATUS_OK,
                escaped_name,
                escaped_contract)))
            {
                sendstring_plaintext(s, buffer, context);
                sent = TRUE;
            }
        }
        else {

            if (SUCCEEDED(StringCchPrintf(buffer,
                response_chars,
                L"%ws{\"path\":\"%ws\"}\r\n",
                WDEP_STATUS_OK,
                escaped_name)))
            {
                sendstring_plaintext(s, buffer, context);
                sent = TRUE;
            }
        }

    } while (FALSE);

    //
    // Cleanup.
    //
    if (buffer)
        heap_free(NULL, buffer);

    if (escaped_name)
        heap_free(NULL, escaped_name);

    if (escaped_contract)
        heap_free(NULL, escaped_contract);

    if (resolved_name)
        heap_free(NULL, resolved_name);

    if (resolved_contract)
        heap_free(NULL, resolved_contract);

    //
    // Send an error if no successful response was attempted.
    //
    if (!sent) {
        sendstring_plaintext_no_track(s, WDEP_STATUS_500);
    }
}

/*
* cmd_close
*
* Purpose:
*
* Closes currently opened module and frees associated context.
*
*/
void cmd_close(
    _In_ pmodule_ctx context
)
{
    if (context) {

        pe32close(context->module);

        if (context->filename) {
            heap_free(NULL, context->filename);
        }

        if (context->directory) {
            heap_free(NULL, context->directory);
        }

        heap_free(NULL, context);
    }
}

/*
* cmd_open
*
* Purpose:
*
* Open module and allocate associated context.
*
*/
pmodule_ctx cmd_open(
    _In_ SOCKET s,
    _In_ LPCWSTR params
)
{
    BOOL bResult = FALSE;
    ULONG param_length;
    SIZE_T sz;
    PWCH file_name = NULL;
    pmodule_ctx context;
    WCHAR option_buffer[100];

    do {

        context = (pmodule_ctx)heap_calloc(NULL, sizeof(module_ctx));
        if (context == NULL) {
            sendstring_plaintext_no_track(s, WDEP_STATUS_500);
            break;
        }

        sz = (wcslen(params) + 1) * sizeof(WCHAR);
        file_name = (PWCH)heap_calloc(NULL, sz);
        if (file_name == NULL) {
            sendstring_plaintext_no_track(s, WDEP_STATUS_500);
            break;
        }

        context->allocation_granularity = gsup.dwAllocationGranularity;

        param_length = 0;
        RtlSecureZeroMemory(&option_buffer, sizeof(option_buffer));

        //
        // Read process_relocs command.
        //
        if (get_params_option(
            params,
            L"process_relocs",
            FALSE,
            NULL,
            0,
            &param_length))
        {
            context->process_relocs = TRUE;
        }

        //
        // Read enable_custom_image_base command and set value.
        //
        if (get_params_option(
            params,
            L"custom_image_base",
            TRUE,
            option_buffer,
            ARRAYSIZE(option_buffer),
            &param_length))
        {
            context->process_relocs = TRUE;
            context->enable_custom_image_base = TRUE;
            context->custom_image_base = strtoul_w(option_buffer);
        }

        //
        // Read usestats command.
        //
        param_length = 0;
        context->enable_call_stats = get_params_option(
            params,
            L"use_stats",
            FALSE,
            NULL,
            0,
            &param_length);

        //
        // pe32open take place here.
        //
        param_length = 0;
        if (get_params_option(
            params,
            L"file",
            TRUE,
            file_name,
            (ULONG)(sz / sizeof(WCHAR)),
            &param_length))
        {
            sz = (1 + wcslen(file_name)) * sizeof(WCHAR);
            context->filename = (PWCH)heap_calloc(NULL, sz);
            if (context->filename) {
                wcscpy_s(context->filename, sz / sizeof(WCHAR), file_name);
            }
            else {
                sendstring_plaintext_no_track(s, WDEP_STATUS_500);
                break;
            }

            context->directory = (PWCH)heap_calloc(NULL, sz);
            if (context->directory) {
                _filepath_w(file_name, context->directory);
            }
            else {
                // Clean up filename if directory alloc fails
                heap_free(NULL, context->filename);
                context->filename = NULL;
                sendstring_plaintext_no_track(s, WDEP_STATUS_500);
                break;
            }

            context->module = pe32open(s, context);
            bResult = context->module != NULL;
            if (bResult) {
                // Remember common fields.
                context->dos_hdr = (PIMAGE_DOS_HEADER)context->module;
                context->nt_file_hdr = (PIMAGE_FILE_HEADER)(context->module + sizeof(DWORD) + context->dos_hdr->e_lfanew);
            }
        }
        else {
            sendstring_plaintext_no_track(s, WDEP_STATUS_400);          
        }

    } while (FALSE);

    if (!bResult) {
        if (context) {
            if (context->filename) {
                heap_free(NULL, context->filename);
            }
            if (context->directory) {
                heap_free(NULL, context->directory);
            }
            heap_free(NULL, context);
            context = NULL;
        }
    }

    if (file_name != NULL) {
        heap_free(NULL, file_name);
    }

    return context;
}
