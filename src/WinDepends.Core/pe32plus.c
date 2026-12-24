/*
*  File: pe32plus.c
*
*  Created on: Jul 11, 2024
*
*  Modified on: Dec 23, 2026
*
*      Project: WinDepends.Core
*
*      Author: WinDepends dev team
*/

#include "core.h"
#include "pe32plus.h"
#include "vsverinfo.h"

DWORD PAGE_ALIGN(DWORD p)
{
    DWORD r = p % PAGE_SIZE;
    if (r == 0)
        return p;

    return p + PAGE_SIZE - r;
}

DWORD ALIGN_UP(DWORD p, DWORD a)
{
    DWORD r;

    if (a == 0)
        return p;

    r = p % a;
    if (r == 0)
        return p;
    
    if (p > MAXDWORD - (a - r))
        return MAXDWORD;

    return p + a - r;
}

DWORD ALIGN_DOWN(DWORD p, DWORD a)
{
    if (a == 0)
        return p;
    return p - (p % a);
}

static BOOL is_power_of_two(DWORD x)
{
    if (x == 0)
        return FALSE;
    return (x & (x - 1)) == 0;
}

/*
* relocimage
*
* Purpose:
*
* Send exception information to the client.
*
*/
BOOL relocimage(
    _In_ LPVOID MappedView,
    _In_ LPVOID RebaseFrom,
    _In_ PIMAGE_BASE_RELOCATION RelData,
    _In_ ULONG RelDataSize,
    _In_ ULONG ImageSize)
{
    ULONG       p = 0, block_size;
    LPWORD      entry;
    LONG64      delta = (ULONG_PTR)MappedView - (ULONG_PTR)RebaseFrom;
    LONG64      rel, * ptr;
    ULONG_PTR   target;

    PIMAGE_BASE_RELOCATION next_block, RelData0 = RelData;

    if ((RelDataSize < sizeof(IMAGE_BASE_RELOCATION)) ||
        !valid_image_range((ULONG_PTR)RelData, RelDataSize, (ULONG_PTR)MappedView, ImageSize))
    {
        return FALSE;
    }

    /* validate */
    while (p < RelDataSize)
    {
        block_size = RelData->SizeOfBlock;
        if ((block_size < sizeof(IMAGE_BASE_RELOCATION)) ||
            (p + block_size > RelDataSize) ||
            (block_size % sizeof(WORD) != 0))
        {
            return FALSE;
        }

        next_block = (PIMAGE_BASE_RELOCATION)((LPBYTE)RelData + block_size);
        for (entry = (LPWORD)(RelData + 1); entry < (LPWORD)next_block; ++entry)
        {
            switch (*entry >> 12)
            {
            case IMAGE_REL_BASED_HIGHLOW:
            case IMAGE_REL_BASED_DIR64:
            case IMAGE_REL_BASED_ABSOLUTE:
                break;
            default:
                /* unsupported reloc found */
                return FALSE;
            }
        }
        p += block_size;
        RelData = next_block;
    }

    if (p != RelDataSize)
        return FALSE;

    /* do relocate */
    p = 0;
    RelData = RelData0;
    while (p < RelDataSize)
    {
        block_size = RelData->SizeOfBlock;
        next_block = (PIMAGE_BASE_RELOCATION)((LPBYTE)RelData + block_size);
        for (entry = (LPWORD)(RelData + 1); entry < (LPWORD)next_block; ++entry)
        {
            switch (*entry >> 12)
            {
            case IMAGE_REL_BASED_HIGHLOW:
                target = (ULONG_PTR)MappedView + RelData->VirtualAddress + (*entry & 0x0fff);
                if (!valid_image_range(target, sizeof(ULONG), (ULONG_PTR)MappedView, ImageSize))
                    return FALSE;
                ptr = (LONG64*)target;
                rel = *(PULONG)ptr; // need zero extend value here (movzx)
                rel += delta;
                *(PLONG)ptr = (LONG)rel;
                break;
            case IMAGE_REL_BASED_DIR64:
                target = (ULONG_PTR)MappedView + RelData->VirtualAddress + (*entry & 0x0fff);
                if (!valid_image_range(target, sizeof(LONG64), (ULONG_PTR)MappedView, ImageSize))
                    return FALSE;
                ptr = (LONG64*)target;
                rel = *ptr;
                rel += delta;
                *ptr = rel;
                break;
            case IMAGE_REL_BASED_ABSOLUTE:
                // no relocation needed
                break;
            default:
                /* unsupported reloc found */
                return FALSE;
            }
        }
        p += block_size;
        RelData = next_block;
    }

    return TRUE;
}

/*
* get_datadirs
*
* Purpose:
*
* Return list of DataDirectories.
*
*/
BOOL get_datadirs(
    _In_ SOCKET s,
    _In_opt_ pmodule_ctx context
)
{
    BOOL        status = FALSE;
    HRESULT     hr;
    DWORD       dir_limit, c;
    SIZE_T      remaining;
    PWSTR       endPtr;
    LIST_ENTRY  msg_lh;
    WCHAR       text[WDEP_MSG_LENGTH_SMALL];

    define_3264_union(IMAGE_OPTIONAL_HEADER, opt_file_hdr);

    if (context == NULL) {
        sendstring_plaintext_no_track(s, WDEP_STATUS_501);
        return FALSE;
    }

    __try {

        if (!context->module)
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_404);
            return FALSE;
        }

        InitializeListHead(&msg_lh);

        opt_file_hdr.opt_file_hdr32 = (IMAGE_OPTIONAL_HEADER32*)((PBYTE)context->nt_file_hdr + sizeof(IMAGE_FILE_HEADER));

        mlist_add(&msg_lh, WDEP_STATUS_OK JSON_ARRAY_BEGIN, WSTRING_LEN(WDEP_STATUS_OK JSON_ARRAY_BEGIN));

        switch (opt_file_hdr.opt_file_hdr32->Magic)
        {
        case IMAGE_NT_OPTIONAL_HDR32_MAGIC:

            if (opt_file_hdr.opt_file_hdr32->NumberOfRvaAndSizes > WDEP_MAX_DATA_DIRS)
                dir_limit = WDEP_MAX_DATA_DIRS;
            else
                dir_limit = opt_file_hdr.opt_file_hdr32->NumberOfRvaAndSizes;

            for (c = 0; c < dir_limit; ++c)
            {
                if (c > 0)
                    mlist_add(&msg_lh, JSON_COMMA, JSON_COMMA_LEN);

                hr = StringCchPrintfEx(text, WDEP_MSG_LENGTH_SMALL,
                    &endPtr,
                    (size_t*)&remaining,
                    0,
                    L"{\"vaddress\":%u,\"size\":%u}",
                    opt_file_hdr.opt_file_hdr32->DataDirectory[c].VirtualAddress,
                    opt_file_hdr.opt_file_hdr32->DataDirectory[c].Size
                );

                if (SUCCEEDED(hr)) {
                    mlist_add(&msg_lh, text, endPtr - text);
                }
            }
            break;

        case IMAGE_NT_OPTIONAL_HDR64_MAGIC:

            if (opt_file_hdr.opt_file_hdr64->NumberOfRvaAndSizes > WDEP_MAX_DATA_DIRS)
                dir_limit = WDEP_MAX_DATA_DIRS;
            else
                dir_limit = opt_file_hdr.opt_file_hdr64->NumberOfRvaAndSizes;

            for (c = 0; c < dir_limit; ++c)
            {
                if (c > 0)
                    mlist_add(&msg_lh, JSON_COMMA, JSON_COMMA_LEN);

                hr = StringCchPrintfEx(text, WDEP_MSG_LENGTH_SMALL,
                    &endPtr,
                    (size_t*)&remaining,
                    0,
                    L"{\"vaddress\":%u,\"size\":%u}",
                    opt_file_hdr.opt_file_hdr64->DataDirectory[c].VirtualAddress,
                    opt_file_hdr.opt_file_hdr64->DataDirectory[c].Size
                );

                if (SUCCEEDED(hr)) {
                    mlist_add(&msg_lh, text, endPtr - text);
                }
            }

            break;
        }

        mlist_add(&msg_lh, L"]\r\n", WSTRING_LEN(L"]\r\n"));
        mlist_traverse(&msg_lh, mlist_send, s, context);

        status = TRUE;
    }
    __except (ex_filter_dbg(context->filename, GetExceptionCode(), GetExceptionInformation()))
    {
        printf("exception in get_datadirs\r\n");
        mlist_traverse(&msg_lh, mlist_free, s, NULL);
        report_exception_to_client(s, ex_datadirs, GetExceptionCode());
    }

    return status;
}

/*
* get_headers
*
* Purpose:
*
* Return file header, optional header, debug directories information.
*
*/
BOOL get_headers(
    _In_ SOCKET s,
    _In_opt_ pmodule_ctx context
)
{
    BOOL        status = FALSE;
    ULONG       i;
    DWORD       dir_base = 0, dir_size = 0, dllchars_ex = 0, image_size = 0;
    DWORD       hdr_chars, hdr_subsystem;
    HRESULT     hr;
    PWCHAR      manifest = NULL;
    SIZE_T      remaining, manifest_len;
    PWSTR       endPtr;
    LIST_ENTRY  msg_lh;

#define WDEP_TEXT_BUFFER_SIZE 16384
    static __declspec(thread) WCHAR header_buffer[WDEP_TEXT_BUFFER_SIZE];
    PIMAGE_DEBUG_DIRECTORY  pdbg = NULL;

    define_3264_union(IMAGE_OPTIONAL_HEADER, opt_file_hdr);

    if (context == NULL) {
        sendstring_plaintext_no_track(s, WDEP_STATUS_501);
        return FALSE;
    }

    __try
    {
        if (!context->module)
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_404);
            return FALSE;
        }

        InitializeListHead(&msg_lh);

        opt_file_hdr.opt_file_hdr32 = (IMAGE_OPTIONAL_HEADER32*)((PBYTE)context->nt_file_hdr + sizeof(IMAGE_FILE_HEADER));

        mlist_add(&msg_lh, JSON_RESPONSE_BEGIN, JSON_RESPONSE_BEGIN_LEN);

        hdr_chars = context->nt_file_hdr->Characteristics;

        header_buffer[0] = 0;
        hr = StringCchPrintfEx(header_buffer, WDEP_TEXT_BUFFER_SIZE,
            &endPtr, (size_t*)&remaining, 0,
            L"\"ImageFileHeader\":{"
            L"\"Machine\":%u,"
            L"\"NumberOfSections\":%u,"
            L"\"TimeDateStamp\":%u,"
            L"\"PointerToSymbolTable\":%u,"
            L"\"NumberOfSymbols\":%u,"
            L"\"SizeOfOptionalHeader\":%u,"
            L"\"Characteristics\":%u},",
            context->nt_file_hdr->Machine,
            context->nt_file_hdr->NumberOfSections,
            context->nt_file_hdr->TimeDateStamp,
            context->nt_file_hdr->PointerToSymbolTable,
            context->nt_file_hdr->NumberOfSymbols,
            context->nt_file_hdr->SizeOfOptionalHeader,
            context->nt_file_hdr->Characteristics
        );

        if (SUCCEEDED(hr)) {
            mlist_add(&msg_lh, header_buffer, endPtr - header_buffer);
        }

        switch (opt_file_hdr.opt_file_hdr32->Magic)
        {
        case IMAGE_NT_OPTIONAL_HDR32_MAGIC:
            image_size = opt_file_hdr.opt_file_hdr32->SizeOfImage;
            hdr_subsystem = opt_file_hdr.opt_file_hdr32->Subsystem;

            get_pe_dirbase_size(opt_file_hdr.opt_file_hdr32, IMAGE_DIRECTORY_ENTRY_DEBUG, dir_base, dir_size);

            hr = StringCchPrintfEx(header_buffer, WDEP_TEXT_BUFFER_SIZE,
                &endPtr, (size_t*)&remaining, 0,
                L"\"ImageOptionalHeader\":{"
                L"\"Magic\":%u,"
                L"\"MajorLinkerVersion\":%u,"
                L"\"MinorLinkerVersion\":%u,"
                L"\"SizeOfCode\":%u,"
                L"\"SizeOfInitializedData\":%u,"
                L"\"SizeOfUninitializedData\":%u,"
                L"\"AddressOfEntryPoint\":%u,"
                L"\"BaseOfCode\":%u,"
                L"\"BaseOfData\":%u,"
                L"\"ImageBase\":%u,"
                L"\"SectionAlignment\":%u,"
                L"\"FileAlignment\":%u,"
                L"\"MajorOperatingSystemVersion\":%u,"
                L"\"MinorOperatingSystemVersion\":%u,"
                L"\"MajorImageVersion\":%u,"
                L"\"MinorImageVersion\":%u,"
                L"\"MajorSubsystemVersion\":%u,"
                L"\"MinorSubsystemVersion\":%u,"
                L"\"Win32VersionValue\":%u,"
                L"\"SizeOfImage\":%u,"
                L"\"SizeOfHeaders\":%u,"
                L"\"CheckSum\":%u,"
                L"\"Subsystem\":%u,"
                L"\"DllCharacteristics\":%u,"
                L"\"SizeOfStackReserve\":%u,"
                L"\"SizeOfStackCommit\":%u,"
                L"\"SizeOfHeapReserve\":%u,"
                L"\"SizeOfHeapCommit\":%u,"
                L"\"LoaderFlags\":%u,"
                L"\"NumberOfRvaAndSizes\":%u}",
                opt_file_hdr.opt_file_hdr32->Magic,
                opt_file_hdr.opt_file_hdr32->MajorLinkerVersion,
                opt_file_hdr.opt_file_hdr32->MinorLinkerVersion,
                opt_file_hdr.opt_file_hdr32->SizeOfCode,
                opt_file_hdr.opt_file_hdr32->SizeOfInitializedData,
                opt_file_hdr.opt_file_hdr32->SizeOfUninitializedData,
                opt_file_hdr.opt_file_hdr32->AddressOfEntryPoint,
                opt_file_hdr.opt_file_hdr32->BaseOfCode,
                opt_file_hdr.opt_file_hdr32->BaseOfData,
                opt_file_hdr.opt_file_hdr32->ImageBase,
                opt_file_hdr.opt_file_hdr32->SectionAlignment,
                opt_file_hdr.opt_file_hdr32->FileAlignment,
                opt_file_hdr.opt_file_hdr32->MajorOperatingSystemVersion,
                opt_file_hdr.opt_file_hdr32->MinorOperatingSystemVersion,
                opt_file_hdr.opt_file_hdr32->MajorImageVersion,
                opt_file_hdr.opt_file_hdr32->MinorImageVersion,
                opt_file_hdr.opt_file_hdr32->MajorSubsystemVersion,
                opt_file_hdr.opt_file_hdr32->MinorSubsystemVersion,
                opt_file_hdr.opt_file_hdr32->Win32VersionValue,
                opt_file_hdr.opt_file_hdr32->SizeOfImage,
                opt_file_hdr.opt_file_hdr32->SizeOfHeaders,
                opt_file_hdr.opt_file_hdr32->CheckSum,
                opt_file_hdr.opt_file_hdr32->Subsystem,
                opt_file_hdr.opt_file_hdr32->DllCharacteristics,
                opt_file_hdr.opt_file_hdr32->SizeOfStackReserve,
                opt_file_hdr.opt_file_hdr32->SizeOfStackCommit,
                opt_file_hdr.opt_file_hdr32->SizeOfHeapReserve,
                opt_file_hdr.opt_file_hdr32->SizeOfHeapCommit,
                opt_file_hdr.opt_file_hdr32->LoaderFlags,
                opt_file_hdr.opt_file_hdr32->NumberOfRvaAndSizes
            );

            if (SUCCEEDED(hr)) {
                mlist_add(&msg_lh, header_buffer, endPtr - header_buffer);
            }
            break;

        case IMAGE_NT_OPTIONAL_HDR64_MAGIC:
            image_size = opt_file_hdr.opt_file_hdr64->SizeOfImage;
            hdr_subsystem = opt_file_hdr.opt_file_hdr64->Subsystem;

            get_pe_dirbase_size(opt_file_hdr.opt_file_hdr64, IMAGE_DIRECTORY_ENTRY_DEBUG, dir_base, dir_size);

            hr = StringCchPrintfEx(header_buffer, WDEP_TEXT_BUFFER_SIZE,
                &endPtr, (size_t*)&remaining, 0,
                L"\"ImageOptionalHeader\":{"
                L"\"Magic\":%u,"
                L"\"MajorLinkerVersion\":%u,"
                L"\"MinorLinkerVersion\":%u,"
                L"\"SizeOfCode\":%u,"
                L"\"SizeOfInitializedData\":%u,"
                L"\"SizeOfUninitializedData\":%u,"
                L"\"AddressOfEntryPoint\":%u,"
                L"\"BaseOfCode\":%u,"
                L"\"ImageBase\":%llu,"
                L"\"SectionAlignment\":%u,"
                L"\"FileAlignment\":%u,"
                L"\"MajorOperatingSystemVersion\":%u,"
                L"\"MinorOperatingSystemVersion\":%u,"
                L"\"MajorImageVersion\":%u,"
                L"\"MinorImageVersion\":%u,"
                L"\"MajorSubsystemVersion\":%u,"
                L"\"MinorSubsystemVersion\":%u,"
                L"\"Win32VersionValue\":%u,"
                L"\"SizeOfImage\":%u,"
                L"\"SizeOfHeaders\":%u,"
                L"\"CheckSum\":%u,"
                L"\"Subsystem\":%u,"
                L"\"DllCharacteristics\":%u,"
                L"\"SizeOfStackReserve\":%llu,"
                L"\"SizeOfStackCommit\":%llu,"
                L"\"SizeOfHeapReserve\":%llu,"
                L"\"SizeOfHeapCommit\":%llu,"
                L"\"LoaderFlags\":%u,"
                L"\"NumberOfRvaAndSizes\":%u}",
                opt_file_hdr.opt_file_hdr64->Magic,
                opt_file_hdr.opt_file_hdr64->MajorLinkerVersion,
                opt_file_hdr.opt_file_hdr64->MinorLinkerVersion,
                opt_file_hdr.opt_file_hdr64->SizeOfCode,
                opt_file_hdr.opt_file_hdr64->SizeOfInitializedData,
                opt_file_hdr.opt_file_hdr64->SizeOfUninitializedData,
                opt_file_hdr.opt_file_hdr64->AddressOfEntryPoint,
                opt_file_hdr.opt_file_hdr64->BaseOfCode,
                opt_file_hdr.opt_file_hdr64->ImageBase,
                opt_file_hdr.opt_file_hdr64->SectionAlignment,
                opt_file_hdr.opt_file_hdr64->FileAlignment,
                opt_file_hdr.opt_file_hdr64->MajorOperatingSystemVersion,
                opt_file_hdr.opt_file_hdr64->MinorOperatingSystemVersion,
                opt_file_hdr.opt_file_hdr64->MajorImageVersion,
                opt_file_hdr.opt_file_hdr64->MinorImageVersion,
                opt_file_hdr.opt_file_hdr64->MajorSubsystemVersion,
                opt_file_hdr.opt_file_hdr64->MinorSubsystemVersion,
                opt_file_hdr.opt_file_hdr64->Win32VersionValue,
                opt_file_hdr.opt_file_hdr64->SizeOfImage,
                opt_file_hdr.opt_file_hdr64->SizeOfHeaders,
                opt_file_hdr.opt_file_hdr64->CheckSum,
                opt_file_hdr.opt_file_hdr64->Subsystem,
                opt_file_hdr.opt_file_hdr64->DllCharacteristics,
                opt_file_hdr.opt_file_hdr64->SizeOfStackReserve,
                opt_file_hdr.opt_file_hdr64->SizeOfStackCommit,
                opt_file_hdr.opt_file_hdr64->SizeOfHeapReserve,
                opt_file_hdr.opt_file_hdr64->SizeOfHeapCommit,
                opt_file_hdr.opt_file_hdr64->LoaderFlags,
                opt_file_hdr.opt_file_hdr64->NumberOfRvaAndSizes
            );

            if (SUCCEEDED(hr)) {
                mlist_add(&msg_lh, header_buffer, endPtr - header_buffer);
            }
            break;

        default:
            __leave;
        }

        //
        // Debug directories listing.
        // The end bracket should always be after that.
        //
        mlist_add(&msg_lh, JSON_DEBUG_DIRECTORY_START, JSON_DEBUG_DIRECTORY_START_LEN);

        pdbg = (PIMAGE_DEBUG_DIRECTORY)(context->module + dir_base);
        if (valid_image_range((ULONG_PTR)pdbg, sizeof(IMAGE_DEBUG_DIRECTORY), (ULONG_PTR)context->module, image_size))
        {

            for (i = 0; dir_size >= sizeof(IMAGE_DEBUG_DIRECTORY); dir_size -= sizeof(IMAGE_DEBUG_DIRECTORY), ++pdbg, i++)
            {
                if (!valid_image_range((ULONG_PTR)pdbg, sizeof(IMAGE_DEBUG_DIRECTORY),
                    (ULONG_PTR)context->module, image_size))
                {
                    break;
                }

                if ((pdbg->Type == IMAGE_DEBUG_TYPE_EX_DLLCHARACTERISTICS) &&
                    (pdbg->AddressOfRawData < image_size - sizeof(DWORD)) &&
                    dllchars_ex == 0)
                {
                    dllchars_ex = *(PDWORD)(context->module + pdbg->AddressOfRawData);
                }

                if (i > 0)
                    mlist_add(&msg_lh, JSON_COMMA, JSON_COMMA_LEN);

                hr = StringCchPrintfEx(header_buffer, WDEP_TEXT_BUFFER_SIZE,
                    &endPtr, (size_t*)&remaining, 0,
                    L"{\"Characteristics\":%u,"
                    L"\"TimeDateStamp\":%u,"
                    L"\"MajorVersion\":%u,"
                    L"\"MinorVersion\":%u,"
                    L"\"Type\":%u,"
                    L"\"SizeOfData\":%u,"
                    L"\"AddressOfRawData\":%u,"
                    L"\"PointerToRawData\":%u}",
                    pdbg->Characteristics,
                    pdbg->TimeDateStamp,
                    pdbg->MajorVersion,
                    pdbg->MinorVersion,
                    pdbg->Type,
                    pdbg->SizeOfData,
                    pdbg->AddressOfRawData,
                    pdbg->PointerToRawData
                );

                if (SUCCEEDED(hr)) {
                    mlist_add(&msg_lh, header_buffer, endPtr - header_buffer);
                }
            }
        }

        //
        // Debug directories end. 
        // The end bracket here.
        //
        mlist_add(&msg_lh, JSON_ARRAY_END, JSON_ARRAY_END_LEN);

        VS_FIXEDFILEINFO* vinfo;
        vinfo = PEImageEnumVersionFields((HMODULE)context->module, NULL, NULL, (LPVOID)&header_buffer);
        if (vinfo)
        {
            hr = StringCchPrintfEx(header_buffer, WDEP_TEXT_BUFFER_SIZE,
                &endPtr, (size_t*)&remaining, 0,
                L",\"Version\":{"
                L"\"dwFileVersionMS\":%u,"
                L"\"dwFileVersionLS\":%u,"
                L"\"dwProductVersionMS\":%u,"
                L"\"dwProductVersionLS\":%u}",
                vinfo->dwFileVersionMS,
                vinfo->dwFileVersionLS,
                vinfo->dwProductVersionMS,
                vinfo->dwProductVersionLS
            );

            if (SUCCEEDED(hr)) {
                mlist_add(&msg_lh, header_buffer, endPtr - header_buffer);
            }
        }

        hr = StringCchPrintfEx(header_buffer, WDEP_TEXT_BUFFER_SIZE,
            &endPtr, (size_t*)&remaining, 0,
            L",\"dllcharex\":%u",
            dllchars_ex);

        if (SUCCEEDED(hr)) {
            mlist_add(&msg_lh, header_buffer, endPtr - header_buffer);
        }

        // Query create process manifest, skip dlls and native images
        if ((hdr_chars & IMAGE_FILE_DLL) == 0 &&
            hdr_subsystem != IMAGE_SUBSYSTEM_NATIVE)
        {
            manifest = get_manifest_base64((HMODULE)context->module);
            if (manifest)
            {
                if (SUCCEEDED(StringCchLength(manifest, STRSAFE_MAX_CCH, (size_t*)&manifest_len))) {
                    mlist_add(&msg_lh, L",\"manifest\":\"", WSTRING_LEN(L",\"manifest\":\""));
                    mlist_add(&msg_lh, manifest, manifest_len);
                    mlist_add(&msg_lh, L"\"", WSTRING_LEN(L"\""));
                }
                heap_free(NULL, manifest);
            }
        }

        mlist_add(&msg_lh, L"}\r\n", WSTRING_LEN(L"}\r\n"));
        mlist_traverse(&msg_lh, mlist_send, s, context);
        status = TRUE;
    }
    __except (ex_filter_dbg(context->filename, GetExceptionCode(), GetExceptionInformation()))
    {
        printf("exception in get_headers\r\n");
        mlist_traverse(&msg_lh, mlist_free, s, NULL);
        report_exception_to_client(s, ex_headers, GetExceptionCode());
    }

    return status;
}

/*
* get_exports
*
* Purpose:
*
* Return PE file exports.
*
*/
BOOL get_exports(
    _In_ SOCKET s,
    _In_opt_ pmodule_ctx context
)
{
    BOOL    status = FALSE, names_valid = FALSE, build_ok = TRUE;
    DWORD   dir_base = 0, dir_size = 0, i, * ptrs = NULL, * names = NULL, p, hint, ImageSize = 0, need_comma = 0;
    DWORD   max_funcs = 0, funcs_by_size = 0, max_names = 0, names_by_size = 0;
    HRESULT hr;
    PWORD   name_ordinals = NULL;
    CHAR    *fname, *forwarder;
    PWSTR   endPtr;
    SIZE_T  remaining, len;
    WCHAR   *wname = NULL, *wforward = NULL, *ename = NULL, *eforward = NULL;
    SIZE_T  wname_cch = 1024, wforward_cch = 1024, ename_cch = 2048, eforward_cch = 2048;
    
    PIMAGE_EXPORT_DIRECTORY ExportTable;
    LIST_ENTRY msg_lh;
    WCHAR text_buffer[WDEP_MSG_LENGTH_BIG];

    define_3264_union(IMAGE_OPTIONAL_HEADER, opt_file_hdr);

    if (context == NULL) {
        sendstring_plaintext_no_track(s, WDEP_STATUS_501);
        return FALSE;
    }

    __try
    {
        InitializeListHead(&msg_lh);

        if (!context->module)
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_404);
            return FALSE;
        }

        wname = (WCHAR*)heap_calloc(NULL, wname_cch * sizeof(WCHAR));
        wforward = (WCHAR*)heap_calloc(NULL, wforward_cch * sizeof(WCHAR));
        ename = (WCHAR*)heap_calloc(NULL, ename_cch * sizeof(WCHAR));
        eforward = (WCHAR*)heap_calloc(NULL, eforward_cch * sizeof(WCHAR));
        if (wname == NULL || wforward == NULL || ename == NULL || eforward == NULL) {
            sendstring_plaintext_no_track(s, WDEP_STATUS_500);
            goto cleanup;
        }

        opt_file_hdr.opt_file_hdr32 = (IMAGE_OPTIONAL_HEADER32*)((PBYTE)context->nt_file_hdr + sizeof(IMAGE_FILE_HEADER));
        switch (opt_file_hdr.opt_file_hdr32->Magic)
        {
        case IMAGE_NT_OPTIONAL_HDR32_MAGIC:
            ImageSize = opt_file_hdr.opt_file_hdr32->SizeOfImage;
            get_pe_dirbase_size(opt_file_hdr.opt_file_hdr32, IMAGE_DIRECTORY_ENTRY_EXPORT, dir_base, dir_size);
            break;

        case IMAGE_NT_OPTIONAL_HDR64_MAGIC:
            ImageSize = opt_file_hdr.opt_file_hdr64->SizeOfImage;
            get_pe_dirbase_size(opt_file_hdr.opt_file_hdr64, IMAGE_DIRECTORY_ENTRY_EXPORT, dir_base, dir_size);
            break;

        default:
            goto cleanup;
        }

        if ((dir_base > 0) && (dir_base < ImageSize) &&
            valid_image_range((ULONG_PTR)context->module + dir_base,
                sizeof(IMAGE_EXPORT_DIRECTORY),
                (ULONG_PTR)context->module,
                ImageSize))
        {
            if (!mlist_add(&msg_lh, JSON_RESPONSE_BEGIN, JSON_RESPONSE_BEGIN_LEN)) {
                build_ok = FALSE;
                goto cleanup;
            }

            ExportTable = (PIMAGE_EXPORT_DIRECTORY)(context->module + dir_base);

            // bounds for function array
            if (ExportTable->AddressOfFunctions < ImageSize) {
                funcs_by_size = (DWORD)((ImageSize - ExportTable->AddressOfFunctions) / sizeof(DWORD));
                max_funcs = ExportTable->NumberOfFunctions;
                if (max_funcs > funcs_by_size)
                    max_funcs = funcs_by_size;
                if (max_funcs > WDEP_MAX_EXPORT_FUNCTIONS)
                    max_funcs = WDEP_MAX_EXPORT_FUNCTIONS;
                ptrs = (DWORD*)(context->module + ExportTable->AddressOfFunctions);
            }

            // bounds for names/ordinals
            if (ExportTable->AddressOfNames < ImageSize &&
                ExportTable->AddressOfNameOrdinals < ImageSize)
            {
                names_by_size = (DWORD)((ImageSize - ExportTable->AddressOfNames) / sizeof(DWORD));
                max_names = ExportTable->NumberOfNames;
                if (max_names > names_by_size)
                    max_names = names_by_size;
                if (max_names > max_funcs)
                    max_names = max_funcs;

                names = (DWORD*)(context->module + ExportTable->AddressOfNames);
                name_ordinals = (WORD*)(context->module + ExportTable->AddressOfNameOrdinals);

                if (max_names &&
                    valid_image_range((ULONG_PTR)names, max_names * sizeof(DWORD),
                        (ULONG_PTR)context->module, ImageSize) &&
                    valid_image_range((ULONG_PTR)name_ordinals, max_names * sizeof(WORD),
                        (ULONG_PTR)context->module, ImageSize))
                {
                    names_valid = TRUE;
                }
            }

            hr = StringCchPrintfEx(text_buffer, ARRAYSIZE(text_buffer),
                &endPtr, (size_t*)&remaining, 0,
                L"\"library\":{\"timestamp\":%u,\"entries\":%u,\"named\":%u,\"base\":%u,\"functions\":[",
                ExportTable->TimeDateStamp,
                ExportTable->NumberOfFunctions,
                ExportTable->NumberOfNames,
                ExportTable->Base);

            if (FAILED(hr) || !mlist_add(&msg_lh, text_buffer, endPtr - text_buffer)) {
                build_ok = FALSE;
                goto cleanup;
            }

            for (i = 0; i < max_funcs; ++i)
            {
                if (!valid_image_range((ULONG_PTR)&ptrs[i], sizeof(DWORD), (ULONG_PTR)context->module, ImageSize))
                    break;

                if (!ptrs[i])
                    continue;

                fname = NULL;
                forwarder = "";
                hint = 0;

                if (names_valid) {
                    for (p = 0; p < max_names; ++p) {
                        if (name_ordinals[p] == i) {
                            if (names[p] < ImageSize) {
                                hint = p;
                                fname = (char*)(context->module + names[p]);
                            }
                        }
                    }
                }

                if (fname == NULL) {
                    hint = MAXDWORD32;
                    fname = "";
                }

                if ((ptrs[i] >= dir_base) && ((ptrs[i] - dir_base) < dir_size) &&
                    (ptrs[i] < ImageSize))
                {
                    forwarder = (char*)context->module + ptrs[i];
                }

                if (need_comma > 0) {
                    if (!mlist_add(&msg_lh, JSON_COMMA, JSON_COMMA_LEN)) {
                        build_ok = FALSE;
                        goto cleanup;
                    }
                }

                wname[0] = 0; wforward[0] = 0; ename[0] = 0; eforward[0] = 0;

                if (*fname) {
                    MultiByteToWideChar(CP_ACP, 0, fname, -1, wname, (int)wname_cch);
                    if (!json_escape_string(wname, ename, ename_cch, &len)) ename[0] = 0;
                }

                if (*forwarder) {
                    MultiByteToWideChar(CP_ACP, 0, forwarder, -1, wforward, (int)wforward_cch);
                    if (!json_escape_string(wforward, eforward, eforward_cch, &len)) eforward[0] = 0;
                }

                hr = StringCchPrintfEx(text_buffer, ARRAYSIZE(text_buffer),
                    &endPtr, (size_t*)&remaining, 0,
                    L"{\"ordinal\":%u,"
                    L"\"hint\":%u,"
                    L"\"name\":\"%ws\","
                    L"\"pointer\":%u,"
                    L"\"forward\":\"%ws\"}",
                    ExportTable->Base + i, hint, ename, ptrs[i], eforward);

                if (FAILED(hr) || !mlist_add(&msg_lh, text_buffer, endPtr - text_buffer)) {
                    build_ok = FALSE;
                    goto cleanup;
                }

                need_comma = 1;
            }
            if (!mlist_add(&msg_lh, L"]}}", WSTRING_LEN(L"]}}"))) {
                build_ok = FALSE;
                goto cleanup;
            }
        }
        else {
            if (!mlist_add(&msg_lh, JSON_RESPONSE_BEGIN, JSON_RESPONSE_BEGIN_LEN)) {
                build_ok = FALSE;
                goto cleanup;
            }
            hr = StringCchPrintfEx(text_buffer, ARRAYSIZE(text_buffer),
                &endPtr, (size_t*)&remaining, 0,
                L"\"library\":{"
                L"\"timestamp\":0,"
                L"\"entries\":0,"
                L"\"named\":0,"
                L"\"base\":0,"
                L"\"functions\":[]}}");
            if (FAILED(hr) || !mlist_add(&msg_lh, text_buffer, endPtr - text_buffer)) {
                build_ok = FALSE;
                goto cleanup;
            }
        }

        if (!mlist_add(&msg_lh, L"\r\n", WSTRING_LEN(L"\r\n"))) {
            build_ok = FALSE;
            goto cleanup;
        }

        if (build_ok) {
            if (!mlist_traverse(&msg_lh, mlist_send, s, context)) {
                build_ok = FALSE;
                goto cleanup;
            }
            status = TRUE;
        }
    }
    __except (ex_filter_dbg(context->filename, GetExceptionCode(), GetExceptionInformation()))
    {
        printf("exception in get_exports\r\n");
        mlist_traverse(&msg_lh, mlist_free, s, NULL);
        report_exception_to_client(s, ex_exports, GetExceptionCode());
    }

cleanup:
    if (!IsListEmpty(&msg_lh)) {
        mlist_traverse(&msg_lh, mlist_free, s, NULL);
    }

    if (wname) heap_free(NULL, wname);
    if (wforward) heap_free(NULL, wforward);
    if (ename) heap_free(NULL, ename);
    if (eforward) heap_free(NULL, eforward);
    return status;
}

static BOOL thunk64_entry_valid(
    PBYTE module,
    PIMAGE_THUNK_DATA64 t,
    BOOL rvabased,
    DWORD_PTR image_base,
    DWORD_PTR image_size
)
{
    ULONGLONG v;
    if (!valid_image_range((ULONG_PTR)t, sizeof(IMAGE_THUNK_DATA64), (ULONG_PTR)module, (DWORD)image_size))
        return FALSE;

    v = t->u1.Function;

    if (v == 0) return FALSE;

    if (v & IMAGE_ORDINAL_FLAG64)
        return TRUE;

    if (rvabased) {
        if (v >= image_size) return FALSE;
        if (v > image_size - sizeof(IMAGE_IMPORT_BY_NAME)) return FALSE;
        return TRUE;
    }
    else {
        if (v < image_base) return FALSE;
        v -= image_base;
        if (v >= image_size) return FALSE;
        if (v > image_size - sizeof(IMAGE_IMPORT_BY_NAME)) return FALSE;
        return TRUE;
    }
}

static BOOL thunk32_entry_valid(
    PBYTE module,
    PIMAGE_THUNK_DATA32 t,
    BOOL rvabased,
    DWORD_PTR image_base,
    DWORD_PTR image_size
)
{
    DWORD v;
    if (!valid_image_range((ULONG_PTR)t, sizeof(IMAGE_THUNK_DATA32), (ULONG_PTR)module, (DWORD)image_size))
        return FALSE;

    v = t->u1.Function;

    if (v == 0) return FALSE;

    if (v & IMAGE_ORDINAL_FLAG32)
        return TRUE;

    if (rvabased) {
        if (v >= image_size) return FALSE;
        if (v > (DWORD)(image_size - sizeof(IMAGE_IMPORT_BY_NAME))) return FALSE;
        return TRUE;
    }
    else {
        if ((DWORD_PTR)v < image_base) return FALSE;
        v = (DWORD)((DWORD_PTR)v - image_base);
        if (v >= image_size) return FALSE;
        if (v > (DWORD)(image_size - sizeof(IMAGE_IMPORT_BY_NAME))) return FALSE;
        return TRUE;
    }
}

static void process_thunks64(
    PBYTE                   module,
    PIMAGE_THUNK_DATA64     thunk,
    PULONG64                bound_table,
    PLIST_ENTRY             msg_lh,
    BOOL                    rvabased,
    DWORD_PTR               image_base,
    DWORD_PTR               image_size,
    BOOL                    has_bound_imports
)
{
    INT     maxCount, i, conv;
    DWORD   fhint = 0, ordinal = 0;
    HRESULT hr;
    ULONG64 fbound = 0;
    SIZE_T  remaining, nameEscLen;
    PWSTR   endPtr;
    PCHAR   strfname = NULL;
    WCHAR   msg_text[WDEP_MSG_LENGTH_BIG];
    WCHAR   nameWide[WDEP_MSG_LENGTH_SMALL];
    WCHAR   nameEsc[WDEP_MSG_LENGTH_MEDIUM];

    PIMAGE_IMPORT_BY_NAME   fname = NULL;
    PIMAGE_THUNK_DATA64     scan;

    scan = thunk;
    maxCount = 0;
    for (i = 0; i < (int)WDEP_MAX_IMPORT_THUNKS; ++i, ++scan) {
        if (!thunk64_entry_valid(module, scan, rvabased, image_base, image_size))
            break;
        ++maxCount;
    }

    for (i = 0; i < maxCount; ++i, ++thunk)
    {
        if (has_bound_imports) {
            fbound = *bound_table;
            if (valid_image_range((ULONG_PTR)bound_table, sizeof(ULONG64),
                (ULONG_PTR)module, (DWORD)image_size)) 
            {
                fbound = *bound_table;
            }
            bound_table++;
        }
        else {
            fbound = 0;
        }

        if ((thunk->u1.Function & IMAGE_ORDINAL_FLAG64) != 0) {
            strfname = "";
            fhint = MAXDWORD32;
            ordinal = IMAGE_ORDINAL64(thunk->u1.Ordinal);
        }
        else {
            if (rvabased) {
                fname = (PIMAGE_IMPORT_BY_NAME)(module + thunk->u1.Function);
            }
            else {
                fname = (PIMAGE_IMPORT_BY_NAME)((DWORD_PTR)module + ((DWORD_PTR)thunk->u1.Function - image_base));
            }

            if (valid_image_structure((DWORD_PTR)module, image_size, (DWORD_PTR)fname, IMAGE_IMPORT_BY_NAME)) {
                strfname = (char*)&fname->Name;
                fhint = fname->Hint;
                ordinal = MAXDWORD32;
            }
            else {
                strfname = (char*)"name resolve error";
                fhint = MAXDWORD32;
                ordinal = MAXDWORD32;
            }
        }

        if (i > 0)
            mlist_add(msg_lh, JSON_COMMA, JSON_COMMA_LEN);

        nameWide[0] = 0;
        nameEsc[0] = 0;

        conv = MultiByteToWideChar(CP_ACP, 0, strfname, -1, nameWide, ARRAYSIZE(nameWide));
        if (conv > 0) {
            nameEscLen = 0;
            if (!json_escape_string(nameWide, nameEsc, ARRAYSIZE(nameEsc), &nameEscLen))
                StringCchCopy(nameEsc, ARRAYSIZE(nameEsc), L"name escape error");
        }
        else {
            StringCchCopy(nameEsc, ARRAYSIZE(nameEsc), L"name convert error");
        }

        hr = StringCchPrintfEx(msg_text, ARRAYSIZE(msg_text),
            &endPtr, (size_t*)&remaining, 0,
            L"{\"ordinal\":%u,\"hint\":%u,\"name\":\"%ws\",\"bound\":%llu}",
            ordinal, fhint, nameEsc, fbound);

        if (SUCCEEDED(hr)) {
            mlist_add(msg_lh, msg_text, endPtr - msg_text);
        }
    }
}

static void process_thunks32(
    PBYTE                   module,
    PIMAGE_THUNK_DATA32     thunk,
    PULONG32                bound_table,
    PLIST_ENTRY             msg_lh,
    BOOL                    rvabased,
    DWORD_PTR               image_base,
    DWORD_PTR               image_size,
    BOOL                    has_bound_imports
)
{
    INT     i, maxCount, conv;
    DWORD   fhint = 0, ordinal = 0;
    HRESULT hr;
    SIZE_T  remaining, nameEscLen;
    ULONG64 fbound = 0;
    PWSTR   endPtr;
    PCHAR   strfname = NULL;
    WCHAR   msg_text[WDEP_MSG_LENGTH_BIG];
    WCHAR   nameWide[WDEP_MSG_LENGTH_SMALL];
    WCHAR   nameEsc[WDEP_MSG_LENGTH_MEDIUM];

    PIMAGE_IMPORT_BY_NAME   fname = NULL;
    PIMAGE_THUNK_DATA32     scan;

    scan = thunk;
    maxCount = 0;
    for (i = 0; i < (int)WDEP_MAX_IMPORT_THUNKS; ++i, ++scan) {
        if (!thunk32_entry_valid(module, scan, rvabased, image_base, image_size))
            break;
        ++maxCount;
    }

    for (i = 0; i < maxCount; ++i, ++thunk) {
        if (has_bound_imports) {
            if (valid_image_range((ULONG_PTR)bound_table, sizeof(ULONG32),
                (ULONG_PTR)module, (DWORD)image_size))
            {
                fbound = *bound_table;
            }
            fbound = *bound_table;
            bound_table++;
        }
        else {
            fbound = 0;
        }

        if ((thunk->u1.Function & IMAGE_ORDINAL_FLAG32) != 0)
        {
            strfname = "";
            fhint = MAXDWORD32;
            ordinal = IMAGE_ORDINAL32(thunk->u1.Ordinal);
        }
        else
        {
            if (rvabased) {
                fname = (PIMAGE_IMPORT_BY_NAME)(module + thunk->u1.Function);
            }
            else {
                fname = (PIMAGE_IMPORT_BY_NAME)((DWORD_PTR)module + ((DWORD_PTR)thunk->u1.Function - image_base));
            }
            if (valid_image_structure((DWORD_PTR)module, image_size, (DWORD_PTR)fname, IMAGE_IMPORT_BY_NAME)) {
                strfname = (char*)&fname->Name;
                fhint = fname->Hint;
                ordinal = MAXDWORD32;
            }
            else {
                strfname = (char*)"name resolve error";
                fhint = MAXDWORD32;
                ordinal = MAXDWORD32;
            }
        }

        if (i > 0)
            mlist_add(msg_lh, JSON_COMMA, JSON_COMMA_LEN);

        nameWide[0] = 0;
        nameEsc[0] = 0;

        conv = MultiByteToWideChar(CP_ACP, 0, strfname, -1, nameWide, ARRAYSIZE(nameWide));
        if (conv > 0) {
            nameEscLen = 0;
            if (!json_escape_string(nameWide, nameEsc, ARRAYSIZE(nameEsc), &nameEscLen))
                StringCchCopy(nameEsc, ARRAYSIZE(nameEsc), L"name escape error");
        }
        else {
            StringCchCopy(nameEsc, ARRAYSIZE(nameEsc), L"name convert error");
        }

        hr = StringCchPrintfEx(msg_text, ARRAYSIZE(msg_text),
            &endPtr, (size_t*)&remaining, 0,
            L"{\"ordinal\":%u,\"hint\":%u,\"name\":\"%ws\",\"bound\":%llu}",
            ordinal, fhint, nameEsc, fbound);

        if (SUCCEEDED(hr)) {
            mlist_add(msg_lh, msg_text, endPtr - msg_text);
        }
    }
}

static BOOL imports_sanity_check(
    _In_ PBYTE module,
    _In_ BOOL image64,
    _In_ DWORD_PTR image_size,
    _In_ DWORD import_dir_rva
)
{
    PIMAGE_IMPORT_DESCRIPTOR imp;
    DWORD libCount = 0;

    if (import_dir_rva == 0 || import_dir_rva >= image_size)
        return TRUE;

    imp = (PIMAGE_IMPORT_DESCRIPTOR)(module + import_dir_rva);

    for (; libCount < WDEP_IMPORT_SANITY_SCAN_MAX_LIBS; ++libCount, ++imp) {

        if (!valid_image_range((ULONG_PTR)imp, sizeof(IMAGE_IMPORT_DESCRIPTOR),
            (ULONG_PTR)module, (DWORD)image_size))
            return TRUE;

        if (imp->Name == 0 && imp->FirstThunk == 0 && imp->OriginalFirstThunk == 0)
            break;

        if (imp->Name >= image_size)
            return FALSE;
        if (imp->FirstThunk >= image_size)
            return FALSE;
        if (imp->OriginalFirstThunk && imp->OriginalFirstThunk >= image_size)
            return FALSE;

        ULONG probes = 0;
        define_3264_union(IMAGE_THUNK_DATA, td);
        if (imp->OriginalFirstThunk && imp->OriginalFirstThunk < image_size)
            td.uptr = module + imp->OriginalFirstThunk;
        else
            td.uptr = module + imp->FirstThunk;

        // Basic probes for import.
        for (probes = 0; probes < WDEP_IMPORT_SANITY_PROBE_THUNKS; ++probes) {
            if (image64) {
                PIMAGE_THUNK_DATA64 t64 = (PIMAGE_THUNK_DATA64)((PBYTE)td.uptr + probes * sizeof(IMAGE_THUNK_DATA64));
                if (!valid_image_range((ULONG_PTR)t64, sizeof(IMAGE_THUNK_DATA64),
                    (ULONG_PTR)module, (DWORD)image_size))
                    break; // stop probing, do not fail
                if (t64->u1.AddressOfData == 0)
                    break;
                // Only fail if non-ordinal and header would be fully outside image
                if ((t64->u1.Function & IMAGE_ORDINAL_FLAG64) == 0) {
                    ULONGLONG rva = t64->u1.Function;
                    if (rva >= image_size)
                        return FALSE;
                }
            }
            else {
                PIMAGE_THUNK_DATA32 t32 = (PIMAGE_THUNK_DATA32)((PBYTE)td.uptr + probes * sizeof(IMAGE_THUNK_DATA32));
                if (!valid_image_range((ULONG_PTR)t32, sizeof(IMAGE_THUNK_DATA32),
                    (ULONG_PTR)module, (DWORD)image_size))
                    break;
                if (t32->u1.AddressOfData == 0)
                    break;
                if ((t32->u1.Function & IMAGE_ORDINAL_FLAG32) == 0) {
                    DWORD rva = t32->u1.Function;
                    if (rva >= image_size)
                        return FALSE;
                }
            }
        }
    }

    return TRUE;
}

/*
* append_import_lib_header
*
* Purpose:
*   Build and append the JSON header fragment for a single import library entry:
*   {"name":"<escaped>","functions":[
*/
_Success_(return != 0)
static BOOL append_import_lib_header(
    _Inout_ PLIST_ENTRY list_head,
    _In_ PCHAR ansiName,
    _Inout_ PDWORD pInvalidCounter,
    _In_ BOOL addComma
)
{
    HRESULT hr;
    size_t  nameLenA;
    SIZE_T  allocWide, allocEsc;
    PWCHAR  wideName;
    PWCHAR  escName;
    SIZE_T  wideLen;
    SIZE_T  escLen;

    hr = StringCchLengthA(ansiName, WDEP_MAX_FUNC_NAME_LEN, &nameLenA);
    if (FAILED(hr)) {
        (*pInvalidCounter)++;
        return FALSE;
    }

    allocWide = nameLenA + 1;
    wideName = (PWCHAR)heap_calloc(NULL, allocWide * sizeof(WCHAR));
    if (wideName == NULL) {
        (*pInvalidCounter)++;
        return FALSE;
    }

    wideLen = ansi_to_wide_copy(ansiName, wideName, allocWide);
    if (wideLen == 0) {
        heap_free(NULL, wideName);
        (*pInvalidCounter)++;
        return FALSE;
    }

    allocEsc = (wideLen * 6) + 1;
    escName = (PWCHAR)heap_calloc(NULL, allocEsc * sizeof(WCHAR));
    if (escName == NULL) {
        heap_free(NULL, wideName);
        (*pInvalidCounter)++;
        return FALSE;
    }

    if (!json_escape_string(wideName, escName, allocEsc, &escLen)) {
        heap_free(NULL, escName);
        heap_free(NULL, wideName);
        (*pInvalidCounter)++;
        return FALSE;
    }

    if (addComma)
        mlist_add(list_head, JSON_COMMA, JSON_COMMA_LEN);

    mlist_add(list_head, L"{\"name\":\"", WSTRING_LEN(L"{\"name\":\""));
    mlist_add(list_head, escName, escLen);
    mlist_add(list_head, L"\",\"functions\":[", WSTRING_LEN(L"\",\"functions\":["));

    heap_free(NULL, escName);
    heap_free(NULL, wideName);
    return TRUE;
}

/*
* get_imports
*
* Purpose:
*
* Return PE file imports.
*
*/
BOOL get_imports(
    _In_ SOCKET s,
    _In_opt_ pmodule_ctx context
)
{
    BOOL                        status = FALSE, has_bound_imports = FALSE;
    DWORD                       si_dir_base = 0, di_dir_base = 0, dirsize = 0, c, import_exception = 0;
    DWORD                       invalid_std_entries = 0, invalid_dl_entries = 0;
    DWORD                       except_code_std = 0, except_code_delay = 0;

    PIMAGE_IMPORT_DESCRIPTOR    SImportTable;
    PIMAGE_DELAYLOAD_DESCRIPTOR DImportTable;

    DWORD_PTR                   ImageBase = 0, ImageSize = 0, SizeOfHeaders = 0;
    DWORD_PTR                   IModuleName, INameTable, delta, boundIAT, processed_libs = 0;

    LIST_ENTRY                  msg_lh, std_lib_lh, delay_lib_lh;

    WCHAR                       msg_text[WDEP_MSG_LENGTH_BIG];

    define_3264_union(IMAGE_THUNK_DATA, thunk_data);
    define_3264_union(ULONG, bound_table);
    define_3264_union(IMAGE_OPTIONAL_HEADER, opt_file_header);

    if (context == NULL) {
        sendstring_plaintext_no_track(s, WDEP_STATUS_501);
        return FALSE;
    }

    __try
    {
        //*(PBYTE)NULL = 0;
        
        if (!context->module)
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_404);
            return FALSE;
        }

        InitializeListHead(&msg_lh);
        InitializeListHead(&std_lib_lh);
        InitializeListHead(&delay_lib_lh);

        opt_file_header.uptr = (PBYTE)context->nt_file_hdr + sizeof(IMAGE_FILE_HEADER);
        switch (opt_file_header.opt_file_header32->Magic)
        {
        case IMAGE_NT_OPTIONAL_HDR32_MAGIC:
            ImageBase = opt_file_header.opt_file_header32->ImageBase;
            ImageSize = opt_file_header.opt_file_header32->SizeOfImage;
            SizeOfHeaders = opt_file_header.opt_file_header32->SizeOfHeaders;
            get_pe_dirbase_size(opt_file_header.opt_file_header32, IMAGE_DIRECTORY_ENTRY_IMPORT, si_dir_base, dirsize);
            get_pe_dirbase_size(opt_file_header.opt_file_header32, IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT, di_dir_base, dirsize);
            break;

        case IMAGE_NT_OPTIONAL_HDR64_MAGIC:
            ImageBase = (DWORD_PTR)opt_file_header.opt_file_header64->ImageBase;
            ImageSize = opt_file_header.opt_file_header64->SizeOfImage;
            SizeOfHeaders = opt_file_header.opt_file_header64->SizeOfHeaders;
            get_pe_dirbase_size(opt_file_header.opt_file_header64, IMAGE_DIRECTORY_ENTRY_IMPORT, si_dir_base, dirsize);
            get_pe_dirbase_size(opt_file_header.opt_file_header64, IMAGE_DIRECTORY_ENTRY_DELAY_IMPORT, di_dir_base, dirsize);
            break;

        default:
            __leave;
        }

        // Build list for usual import.
        processed_libs = 0;

        __try {

            if (!imports_sanity_check(context->module,
                context->image_64bit,
                ImageSize,
                si_dir_base))
            {
                import_exception |= 1;
                except_code_std = (ULONG)STATUS_INVALID_IMAGE_FORMAT;
                status = TRUE;
                __leave;
            }

            if ((si_dir_base > 0) && (si_dir_base < ImageSize))
            {
                SImportTable = (PIMAGE_IMPORT_DESCRIPTOR)(context->module + si_dir_base);
                for (c = 0;
                    SImportTable->Name && SImportTable->FirstThunk &&
                    c < WDEP_MAX_IMPORT_LIBRARIES;
                    ++SImportTable, ++c)
                {
                    if (!valid_image_range((ULONG_PTR)SImportTable, sizeof(IMAGE_IMPORT_DESCRIPTOR),
                        (ULONG_PTR)context->module, (DWORD)ImageSize))
                    {
                        break;
                    }

                    if (!append_import_lib_header(&std_lib_lh,
                        (char*)context->module + SImportTable->Name,
                        &invalid_std_entries,
                        (processed_libs > 0)))
                    {
                        continue;
                    }

                    bound_table.uptr = NULL;
                    if ((SImportTable->OriginalFirstThunk < SizeOfHeaders) || (SImportTable->OriginalFirstThunk > ImageSize))
                        thunk_data.uptr = context->module + SImportTable->FirstThunk;
                    else
                        thunk_data.uptr = context->module + SImportTable->OriginalFirstThunk;

                    if (SImportTable->TimeDateStamp)
                        bound_table.uptr = context->module + SImportTable->FirstThunk;

                    has_bound_imports = (bound_table.uptr != NULL);

                    if (context->image_64bit)
                        process_thunks64(context->module, thunk_data.thunk_data64,
                            bound_table.bound_table64, &std_lib_lh, TRUE, ImageBase, ImageSize, has_bound_imports);
                    else
                        process_thunks32(context->module, thunk_data.thunk_data32,
                            bound_table.bound_table32, &std_lib_lh, TRUE, ImageBase, ImageSize, has_bound_imports);

                    mlist_add(&std_lib_lh, L"]}", WSTRING_LEN(L"]}"));
#ifdef _DEBUG
                    mlist_debug_dump(&std_lib_lh);
#endif
                    ++processed_libs;
                }
            }
        }
        __except (ex_filter_dbg(context->filename, GetExceptionCode(), GetExceptionInformation()))
        {
            printf("exception in get_imports (standard)\r\n");
            mlist_traverse(&std_lib_lh, mlist_free, s, NULL);
            InitializeListHead(&std_lib_lh);
            import_exception |= 1;
            except_code_std = GetExceptionCode();
        }
#ifdef _DEBUG
        mlist_debug_dump(&std_lib_lh);
#endif

        // Build list for delay-load import.
        processed_libs = 0;

        __try
        {
            if ((di_dir_base > 0) && (di_dir_base < ImageSize))
            {
                DImportTable = (PIMAGE_DELAYLOAD_DESCRIPTOR)(context->module + di_dir_base);

                for (c = 0;
                    DImportTable->DllNameRVA &&
                    c < WDEP_MAX_IMPORT_LIBRARIES;
                    ++DImportTable, ++c)
                {
                    if (!valid_image_range((ULONG_PTR)DImportTable, sizeof(IMAGE_DELAYLOAD_DESCRIPTOR),
                        (ULONG_PTR)context->module, (DWORD)ImageSize))
                    {
                        break;
                    }

                    IModuleName = DImportTable->DllNameRVA;
                    INameTable = DImportTable->ImportNameTableRVA;
                    delta = (DWORD_PTR)context->module;

                    if (DImportTable->Attributes.RvaBased) {
                        IModuleName += delta;
                        INameTable += delta;
                    }
                    else {
                        IModuleName = DImportTable->DllNameRVA - (DWORD_PTR)ImageBase;
                        INameTable = DImportTable->ImportNameTableRVA - (DWORD_PTR)ImageBase;
                        IModuleName += delta;
                        INameTable += delta;
                    }

                    if (!append_import_lib_header(&delay_lib_lh,
                        (char*)IModuleName,
                        &invalid_dl_entries,
                        (processed_libs > 0)))
                    {
                        continue;
                    }

                    bound_table.uptr = NULL;
                    if (DImportTable->TimeDateStamp != 0) {
                        boundIAT = DImportTable->BoundImportAddressTableRVA;
                        if (DImportTable->Attributes.RvaBased)
                            bound_table.uptr = context->module + boundIAT;
                        else {
                            boundIAT = boundIAT - (DWORD_PTR)ImageBase;
                            bound_table.uptr = context->module + boundIAT;
                        }
                    }

                    thunk_data.uptr = (LPVOID)INameTable;
                    has_bound_imports = (bound_table.uptr != NULL);

                    if (context->image_64bit)
                        process_thunks64(context->module, thunk_data.thunk_data64,
                            bound_table.bound_table64, &delay_lib_lh, DImportTable->Attributes.RvaBased, ImageBase, ImageSize, has_bound_imports);
                    else
                        process_thunks32(context->module, thunk_data.thunk_data32,
                            bound_table.bound_table32, &delay_lib_lh, DImportTable->Attributes.RvaBased, ImageBase, ImageSize, has_bound_imports);

                    mlist_add(&delay_lib_lh, L"]}", WSTRING_LEN(L"]}"));
                    ++processed_libs;
                }
            }
        }
        __except (ex_filter_dbg(context->filename, GetExceptionCode(), GetExceptionInformation()))
        {
            printf("exception in get_imports (delay)\r\n");
            mlist_traverse(&delay_lib_lh, mlist_free, s, NULL);
            InitializeListHead(&delay_lib_lh);
            import_exception |= 2;
            except_code_delay = GetExceptionCode();
        }

        //
        // Build combined output.
        //
        mlist_add(&msg_lh, WDEP_STATUS_OK L"{\"exception\":", WSTRING_LEN(WDEP_STATUS_OK L"{\"exception\":"));
        StringCchPrintf(msg_text, ARRAYSIZE(msg_text), L"%lu", import_exception);
        mlist_add(&msg_lh, msg_text, wcslen(msg_text));

        mlist_add(&msg_lh, L",\"ex_std\":", WSTRING_LEN(L",\"ex_std\":"));
        StringCchPrintf(msg_text, ARRAYSIZE(msg_text), L"%lu", except_code_std);
        mlist_add(&msg_lh, msg_text, wcslen(msg_text));

        mlist_add(&msg_lh, L",\"ex_delay\":", WSTRING_LEN(L",\"ex_delay\":"));
        StringCchPrintf(msg_text, ARRAYSIZE(msg_text), L"%lu", except_code_delay);
        mlist_add(&msg_lh, msg_text, wcslen(msg_text));

        mlist_add(&msg_lh, L",\"inv_std\":", WSTRING_LEN(L",\"inv_std\":"));
        StringCchPrintf(msg_text, ARRAYSIZE(msg_text), L"%lu", invalid_std_entries);
        mlist_add(&msg_lh, msg_text, wcslen(msg_text));

        mlist_add(&msg_lh, L",\"inv_delay\":", WSTRING_LEN(L",\"inv_delay\":"));
        StringCchPrintf(msg_text, ARRAYSIZE(msg_text), L"%lu", invalid_dl_entries);
        mlist_add(&msg_lh, msg_text, wcslen(msg_text));

        mlist_add(&msg_lh, L",\"libraries\":[", WSTRING_LEN(L",\"libraries\":["));
        if (!IsListEmpty(&std_lib_lh))
            mlist_append_to_main(&std_lib_lh, &msg_lh);
        mlist_add(&msg_lh, L"],\"libraries_delay\":[", WSTRING_LEN(L"],\"libraries_delay\":["));
        if (!IsListEmpty(&delay_lib_lh))
            mlist_append_to_main(&delay_lib_lh, &msg_lh);
        mlist_add(&msg_lh, L"]}\r\n", WSTRING_LEN(L"]}\r\n"));

#ifdef _DEBUG
        mlist_debug_dump(&msg_lh);
#endif

        mlist_traverse(&msg_lh, mlist_send, s, context);

        status = TRUE;
    }
    __except (ex_filter_dbg(context->filename, GetExceptionCode(), GetExceptionInformation()))
    {
        printf("exception in get_imports\r\n");
        mlist_traverse(&msg_lh, mlist_free, s, NULL);
        report_exception_to_client(s, ex_imports, GetExceptionCode());
    }

    return status;
}

/*
* pe32open
*
* Purpose:
*
* Create pe file associated context, verify and load PE file.
*
*/
LPBYTE pe32open(
    _In_ SOCKET s,
    _In_opt_ pmodule_ctx context
)
{
    HANDLE              hf = INVALID_HANDLE_VALUE;
    IMAGE_DOS_HEADER    dos_hdr = { 0 };
    IMAGE_FILE_HEADER   nt_file_hdr = { 0 };
    DWORD               iobytes = 0, dwSignature = 0, szOptAndSections,
        vsize, psize, tsize, status = 0, dwRealChecksum = 0, dwLastError = 0, dir_base = 0, dir_size = 0;
    OVERLAPPED          ovl;
    PBYTE               module = NULL;
    INT64               c, image_base;

    BOOL                image_fixed = TRUE, image_dotnet = FALSE;

    PIMAGE_SECTION_HEADER       sections = NULL;
    BY_HANDLE_FILE_INFORMATION  fileinfo = { 0 };
    WCHAR                       text[WDEP_MSG_LENGTH_BIG];

    define_3264_union(IMAGE_OPTIONAL_HEADER, opt_file_hdr);

    if (context == NULL || context->filename == NULL) {
        sendstring_plaintext_no_track(s, WDEP_STATUS_501);
        return FALSE;
    }

    opt_file_hdr.uptr = NULL;

    __try
    {
        context->image_fixed = TRUE;
        context->image_64bit = FALSE;

        // Open input file
        hf = CreateFile(context->filename, GENERIC_READ | SYNCHRONIZE, FILE_SHARE_READ, NULL, OPEN_EXISTING, 0, NULL);
        if (hf == INVALID_HANDLE_VALUE)
        {
            DEBUG_PRINT_LASTERROR("pe32open: CreateFile");
            sendstring_plaintext_no_track(s, WDEP_STATUS_404);
            __leave;
        }

        // Get file information
        if (!GetFileInformationByHandle(hf, &fileinfo))
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_404);
            __leave;
        }

        context->file_size.LowPart = fileinfo.nFileSizeLow;
        context->file_size.HighPart = fileinfo.nFileSizeHigh;

        // Read DOS header
        if (!ReadFile(hf, &dos_hdr, sizeof(dos_hdr), &iobytes, NULL))
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_403);
            __leave;
        }

        // Validate DOS header
        if ((iobytes != sizeof(dos_hdr)) || (dos_hdr.e_magic != IMAGE_DOS_SIGNATURE)
            || (dos_hdr.e_lfanew <= 0) || ((DWORD)dos_hdr.e_lfanew >= fileinfo.nFileSizeLow))
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_415);
            __leave;
        }

        RtlZeroMemory(&ovl, sizeof(ovl));
        ovl.Offset = dos_hdr.e_lfanew;
        if (!ReadFile(hf, &dwSignature, sizeof(dwSignature), &iobytes, &ovl))
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_403);
            __leave;
        }

        // Validate PE signature
        if ((iobytes != sizeof(dwSignature)) || (dwSignature != IMAGE_NT_SIGNATURE))
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_415);
            __leave;
        }

        // Read COFF header
        RtlZeroMemory(&ovl, sizeof(ovl));
        ovl.Offset = dos_hdr.e_lfanew + sizeof(dwSignature);
        if (!ReadFile(hf, &nt_file_hdr, sizeof(nt_file_hdr), &iobytes, &ovl))
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_403);
            __leave;
        }
        if (iobytes != sizeof(nt_file_hdr))
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_415);
            __leave;
        }

        RtlZeroMemory(&ovl, sizeof(ovl));
        ovl.Offset = dos_hdr.e_lfanew + sizeof(dwSignature) + IMAGE_SIZEOF_FILE_HEADER;

#pragma region CHECKSUM

        // Verify the optional header (CheckSum field) lies within the file
        // before dereferencing it through the file mapping.
        if ((((ULONGLONG)fileinfo.nFileSizeHigh << 32) | fileinfo.nFileSizeLow) <
            ((ULONGLONG)ovl.Offset + FIELD_OFFSET(IMAGE_OPTIONAL_HEADER64, CheckSum) + sizeof(ULONG)))
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_415);
            __leave;
        }

        // Calculate checksum via memory mapping
        HANDLE hm = CreateFileMapping(hf, NULL, PAGE_READONLY, 0, 0, NULL);
        if (hm != NULL)
        {
            PVOID mapping = MapViewOfFile(hm, FILE_MAP_READ, 0, 0, 0);
            if (mapping != NULL)
            {
                opt_file_hdr.opt_file_hdr64 = (PIMAGE_OPTIONAL_HEADER64)((PBYTE)mapping + ovl.Offset);
                dwRealChecksum = calc_mapped_file_chksum(mapping, fileinfo.nFileSizeLow, (PUSHORT)&opt_file_hdr.opt_file_hdr64->CheckSum);
                UnmapViewOfFile(mapping);
            }
            CloseHandle(hm);
        }
#pragma endregion

        // Allocate memory for optional header and sections
        szOptAndSections = nt_file_hdr.SizeOfOptionalHeader + nt_file_hdr.NumberOfSections * IMAGE_SIZEOF_SECTION_HEADER;
        if (szOptAndSections < PAGE_SIZE)
            szOptAndSections = PAGE_SIZE;

        opt_file_hdr.opt_file_hdr64 = VirtualAllocEx(GetCurrentProcess(), NULL, szOptAndSections,
            MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);

        if (!opt_file_hdr.opt_file_hdr64)
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_500);
            __leave;
        }

        // Read optional header and section headers
        if (!ReadFile(hf, opt_file_hdr.opt_file_hdr64, szOptAndSections, &iobytes, &ovl))
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_403);
            __leave;
        }

        sections = (PIMAGE_SECTION_HEADER)((PBYTE)opt_file_hdr.opt_file_hdr64 + nt_file_hdr.SizeOfOptionalHeader);

        // Validate PE magic number
        if (opt_file_hdr.opt_file_hdr64->Magic != IMAGE_NT_OPTIONAL_HDR32_MAGIC &&
            opt_file_hdr.opt_file_hdr64->Magic != IMAGE_NT_OPTIONAL_HDR64_MAGIC)
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_415);
            __leave;
        }

        context->image_64bit = (opt_file_hdr.opt_file_hdr64->Magic == IMAGE_NT_OPTIONAL_HDR64_MAGIC);

        // Validate section and file alignment
        DWORD sec_align, file_align;
        if (context->image_64bit) {
            sec_align = opt_file_hdr.opt_file_hdr64->SectionAlignment;
            file_align = opt_file_hdr.opt_file_hdr64->FileAlignment;
        }
        else {
            sec_align = opt_file_hdr.opt_file_hdr32->SectionAlignment;
            file_align = opt_file_hdr.opt_file_hdr32->FileAlignment;
        }

        if (sec_align == 0 || file_align == 0 ||
            !is_power_of_two(sec_align) || !is_power_of_two(file_align))
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_415);
            __leave;
        }

        /* checking for sections continuity */
        if (nt_file_hdr.NumberOfSections == 0)
        {
            vsize = PAGE_ALIGN(max((ULONG)dos_hdr.e_lfanew,
                opt_file_hdr.opt_file_hdr64->SizeOfImage));
        }
        else
        {
            vsize = sections[0].VirtualAddress;
        }

        for (c = 0; c < nt_file_hdr.NumberOfSections; ++c)
        {
            if (((sections[c].VirtualAddress % opt_file_hdr.opt_file_hdr64->SectionAlignment) != 0) ||
                (sections[c].VirtualAddress != vsize))
            {
                sendstring_plaintext_no_track(s, WDEP_STATUS_415);
                __leave;
            }

            tsize = sections[c].Misc.VirtualSize;
            psize = sections[c].SizeOfRawData;
            if ((tsize | psize) == 0)
            {
                sendstring_plaintext_no_track(s, WDEP_STATUS_415);
                __leave;
            }

            if (tsize == 0) tsize = psize;
            vsize += ALIGN_UP(tsize, opt_file_hdr.opt_file_hdr64->SectionAlignment);
        }

        vsize = PAGE_ALIGN(vsize);

        if (vsize != PAGE_ALIGN(opt_file_hdr.opt_file_hdr64->SizeOfImage))
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_415);
            __leave;
        }

        /* End of image validation. Begin image loading */

        image_base = (context->image_64bit) ? DEFAULT_APP_ADDRESS_64 : DEFAULT_APP_ADDRESS_32;

        if (context->image_64bit) {
            get_pe_dirbase_size(opt_file_hdr.opt_file_hdr64, IMAGE_DIRECTORY_ENTRY_BASERELOC, dir_base, dir_size);
            if (dir_base && dir_size >= sizeof(IMAGE_BASE_RELOCATION)) {
                image_fixed = FALSE;
            }

            get_pe_dirbase_size(opt_file_hdr.opt_file_hdr64, IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR, dir_base, dir_size);
            if (dir_base && dir_size >= sizeof(IMAGE_COR20_HEADER)) {
                image_dotnet = TRUE;
            }
        }
        else {
            get_pe_dirbase_size(opt_file_hdr.opt_file_hdr32, IMAGE_DIRECTORY_ENTRY_BASERELOC, dir_base, dir_size);
            if (dir_base && dir_size >= sizeof(IMAGE_BASE_RELOCATION)) {
                image_fixed = FALSE;
            }

            get_pe_dirbase_size(opt_file_hdr.opt_file_hdr32, IMAGE_DIRECTORY_ENTRY_COM_DESCRIPTOR, dir_base, dir_size);
            if (dir_base && dir_size >= sizeof(IMAGE_COR20_HEADER)) {
                image_dotnet = TRUE;
            }
        }

        DEBUG_PRINT_FORMATTED("pe32open:\r\n\tprocess_relocs: %li\r\n\tenable_custom_image_base %li\r\n\tcustom_image_base: 0x%lX\r\n\timage_fixed: %li\r\nimage_dotnet: %li\r\n",
            context->process_relocs,
            context->enable_custom_image_base,
            context->custom_image_base,
            image_fixed,
            image_dotnet);

        if (context->enable_custom_image_base) {

            module = VirtualAllocEx(GetCurrentProcess(), (LPVOID)(ULONG_PTR)context->custom_image_base, vsize,
                MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);

            dwLastError = GetLastError();

        }
        else {

            // allocate image buffer below 4GB for x86-32 compatibility
            for (c = image_base; c < MAX_APP_ADDRESS; c += context->allocation_granularity)
            {
                module = VirtualAllocEx(GetCurrentProcess(), (LPVOID)(ULONG_PTR)c, vsize,
                    MEM_RESERVE | MEM_COMMIT, PAGE_READWRITE);

                dwLastError = GetLastError();

                if (module) {
                    DEBUG_PRINT("pe32open: module allocated at 0x%p\r\n", module);
                    break;
                }
                else {
                    DEBUG_PRINT("pe32open: module is not allocated at 0x%p, trying next address\r\n", module);
                }
            }
        }

        if (!module) {
            DEBUG_PRINT("pe32open: module is not allocated, GetLastError 0x%lX\r\n", dwLastError);
            sendstring_plaintext_no_track(s, WDEP_STATUS_502);
            __leave;
        }

        DEBUG_PRINT("pe32open: module allocated at 0x%p\r\n", module);

        // Read PE headers into memory
        RtlZeroMemory(&ovl, sizeof(ovl));
        if (nt_file_hdr.NumberOfSections == 0)
        {
            psize = PAGE_ALIGN(
                max((ULONG)dos_hdr.e_lfanew,
                    opt_file_hdr.opt_file_hdr64->SizeOfImage));
        }
        else
        {
            psize = ALIGN_UP(
                max((ULONG)dos_hdr.e_lfanew, opt_file_hdr.opt_file_hdr64->SizeOfHeaders),
                    opt_file_hdr.opt_file_hdr64->FileAlignment);
        }

        if (psize > vsize) {
            sendstring_plaintext_no_track(s, WDEP_STATUS_415);
            __leave;
        }

        if (!ReadFile(hf, module, psize, &iobytes, &ovl))
        {
            sendstring_plaintext_no_track(s, WDEP_STATUS_403);
            __leave;
        }

        // Read sections into memory
        for (c = 0; c < nt_file_hdr.NumberOfSections; ++c)
        {
            if (sections[c].PointerToRawData == 0)
                continue;

            RtlZeroMemory(&ovl, sizeof(ovl));
            ovl.Offset = ALIGN_DOWN(sections[c].PointerToRawData, opt_file_hdr.opt_file_hdr64->FileAlignment);

            tsize = sections[c].Misc.VirtualSize;
            psize = sections[c].SizeOfRawData;
            if (tsize == 0) tsize = psize;
            tsize = min(tsize, psize);
            tsize = ALIGN_UP(tsize, opt_file_hdr.opt_file_hdr64->FileAlignment);

            if ((sections[c].VirtualAddress > vsize) ||
                (tsize > vsize - sections[c].VirtualAddress))
            {
                sendstring_plaintext_no_track(s, WDEP_STATUS_415);
                __leave;
            }

            if (!ReadFile(hf, module + sections[c].VirtualAddress, tsize, &iobytes, &ovl))
            {
                sendstring_plaintext_no_track(s, WDEP_STATUS_403);
                __leave;
            }
        }

        // Process relocations if needed
        if ((!image_fixed) && context->process_relocs) {

            BOOL relocs_processed = FALSE;

            if (context->image_64bit) {
                get_pe_dirbase_size(opt_file_hdr.opt_file_hdr64, IMAGE_DIRECTORY_ENTRY_BASERELOC, dir_base, dir_size);
                if (dir_base && valid_image_range((ULONG_PTR)module + dir_base, dir_size,
                    (ULONG_PTR)module, vsize))
                {
                    relocs_processed = relocimage(module,
                        (LPVOID)(DWORD_PTR)opt_file_hdr.opt_file_hdr64->ImageBase,
                        (PIMAGE_BASE_RELOCATION)(module + dir_base),
                        dir_size,
                        vsize);
                }
            }
            else {
                get_pe_dirbase_size(opt_file_hdr.opt_file_hdr32, IMAGE_DIRECTORY_ENTRY_BASERELOC, dir_base, dir_size);

                if (dir_base && valid_image_range((ULONG_PTR)module + dir_base, dir_size,
                    (ULONG_PTR)module, vsize))
                {
                    relocs_processed = relocimage(module,
                        (LPVOID)(ULONG_PTR)opt_file_hdr.opt_file_hdr32->ImageBase,
                        (PIMAGE_BASE_RELOCATION)(module + dir_base),
                        dir_size,
                        vsize);
                }
            }

            DEBUG_PRINT("pe32open: module relocation result %li\r\n", relocs_processed);
        }

        context->image_dotnet = image_dotnet;
        context->image_fixed = image_fixed;
        status = 1;
    }
    __finally
    {
        if (_abnormal_termination()) {
            printf("exception in pe32open\r\n");
        }

        if (!status && module) {
            VirtualFreeEx(GetCurrentProcess(), module, 0, MEM_RELEASE);
            module = NULL;
        }

        if (opt_file_hdr.opt_file_hdr64) {
            VirtualFreeEx(GetCurrentProcess(), opt_file_hdr.opt_file_hdr64, 0, MEM_RELEASE);
        }

        if (hf != INVALID_HANDLE_VALUE)
            CloseHandle(hf);
    }

    if (module) {
        StringCchPrintf(text, ARRAYSIZE(text),
            WDEP_STATUS_OK
            L"{\"FileAttributes\":%u,"
            L"\"CreationTimeLow\":%u,"
            L"\"CreationTimeHigh\":%u,"
            L"\"LastWriteTimeLow\":%u,"
            L"\"LastWriteTimeHigh\":%u,"
            L"\"FileSizeHigh\":%u,"
            L"\"FileSizeLow\":%u,"
            L"\"RealChecksum\":%u,"
            L"\"ImageFixed\":%u,"
            L"\"ImageDotNet\":%u}\r\n",
            fileinfo.dwFileAttributes,
            fileinfo.ftCreationTime.dwLowDateTime,
            fileinfo.ftCreationTime.dwHighDateTime,
            fileinfo.ftLastWriteTime.dwLowDateTime,
            fileinfo.ftLastWriteTime.dwHighDateTime,
            fileinfo.nFileSizeHigh,
            fileinfo.nFileSizeLow,
            dwRealChecksum,
            (DWORD)image_fixed,
            (DWORD)image_dotnet
        );
        sendstring_plaintext(s, text, context);
    }

    return module;
}

/*
* pe32close
*
* Purpose:
*
* Free PE file associated context.
*
*/
BOOL pe32close(PBYTE module)
{
    if (module)
        return VirtualFreeEx(GetCurrentProcess(), module, 0, MEM_RELEASE);

    return FALSE;
}
