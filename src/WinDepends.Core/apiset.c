/*
*  File: apiset.c
*
*  Created on: Dec 06, 2024
*
*  Modified on: Dec 24, 2026
*
*      Project: WinDepends.Core
*
*      Author: WinDepends dev team
*/

#include "global.h"

BOOL
NTAPI
ApiSetpValidateNameToResolve(
    _In_ PCUNICODE_STRING ApiSetNameToResolve
)
{
    WCHAR* nameBuffer;
    ULONGLONG nameBufferPrefix;

    if (ApiSetNameToResolve->Length < API_SET_PREFIX_NAME_U_LENGTH) {
        return FALSE;
    }

    nameBuffer = ApiSetNameToResolve->Buffer;
    nameBufferPrefix = API_SET_TO_UPPER_PREFIX(((ULONG64*)nameBuffer)[0]);
    if (nameBufferPrefix != API_SET_PREFIX_API && nameBufferPrefix != API_SET_PREFIX_EXT) {
        return FALSE;
    }

    return TRUE;
}

PAPI_SET_NAMESPACE_ENTRY_V6
NTAPI
ApiSetpSearchForApiSetV6(
    _In_ PAPI_SET_NAMESPACE_V6 ApiSetNamespace,
    _In_ PWCHAR ApiSetNameToResolve,
    _In_ USHORT ApiSetNameToResolveLength
)
{
    WCHAR wch;
    USHORT i;
    ULONG entryHash;
    LONG low, middle, high;
    PAPI_SET_HASH_ENTRY_V6 hashEntry;
    PAPI_SET_NAMESPACE_ENTRY_V6 foundEntry;

    if (!ApiSetNameToResolveLength) {
        return NULL;
    }

    entryHash = 0;

    for (i = 0; i < ApiSetNameToResolveLength; i++) {
        wch = locase_w(ApiSetNameToResolve[i]);
        entryHash = entryHash * ApiSetNamespace->HashMultiplier + wch;
    }

    foundEntry = NULL;
    low = 0;
    middle = 0;
    high = (LONG)ApiSetNamespace->Count - 1;

    while (high >= low) {
        middle = (low + high) >> 1;

        hashEntry = API_SET_HASH_ENTRY_V6(ApiSetNamespace, middle);

        if (entryHash < hashEntry->Hash) {
            high = middle - 1;
        }
        else if (entryHash > hashEntry->Hash) {
            low = middle + 1;
        }
        else {
            foundEntry = API_SET_NAMESPACE_ENTRY_V6(ApiSetNamespace, hashEntry);
            break;
        }
    }

    if (high < low || foundEntry == NULL) {
        return NULL;
    }

    if (0 == gsup.RtlCompareUnicodeStrings(ApiSetNameToResolve,
        ApiSetNameToResolveLength,
        API_SET_NAMESPACE_ENTRY_NAME_V6(ApiSetNamespace, foundEntry),
        foundEntry->HashNameLength / sizeof(WCHAR),
        TRUE))
    {
        return foundEntry;
    }

    return NULL;
}

PAPI_SET_VALUE_ENTRY_V6
NTAPI
ApiSetpSearchForApiSetHostV6(
    _In_ PAPI_SET_NAMESPACE_ENTRY_V6 Entry,
    _In_ WCHAR* ApiSetNameToResolve,
    _In_ USHORT ApiSetNameToResolveLength,
    _In_ PAPI_SET_NAMESPACE_V6 ApiSetNamespace
)
{
    LONG result, low, middle, high;
    PAPI_SET_VALUE_ENTRY_V6 foundEntry;
    PAPI_SET_VALUE_ENTRY_V6 hostEntry;

    foundEntry = API_SET_VALUE_ENTRY_V6(ApiSetNamespace, Entry, 0);

    high = (LONG)(Entry->Count - 1);
    if (!high) {
        return foundEntry;
    }

    low = 1;
    while (low <= high) {
        middle = (low + high) >> 1;

        hostEntry = API_SET_VALUE_ENTRY_V6(ApiSetNamespace, Entry, middle);

        result = gsup.RtlCompareUnicodeStrings(ApiSetNameToResolve,
            ApiSetNameToResolveLength,
            API_SET_VALUE_NAME_V6(ApiSetNamespace, hostEntry),
            hostEntry->NameLength / sizeof(WCHAR),
            TRUE);

        if (result < 0) {
            high = middle - 1;
        }
        else if (result > 0) {
            low = middle + 1;
        }
        else {
            foundEntry = API_SET_VALUE_ENTRY_V6(ApiSetNamespace, Entry, middle);
            break;
        }
    }

    return foundEntry;
}

NTSTATUS
NTAPI
ApiSetResolveToHostV6(
    _In_ PAPI_SET_NAMESPACE ApiSetNamespace,
    _In_ PCUNICODE_STRING ApiSetNameToResolve,
    _In_opt_ PCUNICODE_STRING ParentName,
    _Out_ PUNICODE_STRING Output
)
{
    BOOLEAN resolved = FALSE;
    USHORT effectiveLength;
    WCHAR* nameBuffer, * pwch;
    ULONG nameBufferLength;

    PAPI_SET_NAMESPACE_ENTRY_V6 resolvedNamespaceEntry;
    PAPI_SET_VALUE_ENTRY_V6 hostEntry;

    do {

        if (!ApiSetpValidateNameToResolve(ApiSetNameToResolve))
            break;

        nameBuffer = ApiSetNameToResolve->Buffer;
        nameBufferLength = (ULONG)ApiSetNameToResolve->Length;
        pwch = (WCHAR*)((ULONG_PTR)nameBuffer + nameBufferLength);
        do {
            if (nameBufferLength <= 1)
                break;
            nameBufferLength -= sizeof(WCHAR);
            --pwch;
        } while (*pwch != L'-');

        effectiveLength = (USHORT)(nameBufferLength / sizeof(WCHAR));
        if (!effectiveLength) {
            break;
        }

        resolvedNamespaceEntry = ApiSetpSearchForApiSetV6((PAPI_SET_NAMESPACE_V6)ApiSetNamespace,
            nameBuffer,
            effectiveLength);

        if (!resolvedNamespaceEntry) {
            break;
        }

        if (resolvedNamespaceEntry->Count > 1 && ParentName) {

            hostEntry = ApiSetpSearchForApiSetHostV6(resolvedNamespaceEntry,
                ParentName->Buffer,
                ParentName->Length / sizeof(WCHAR),
                (PAPI_SET_NAMESPACE_V6)ApiSetNamespace);

        }
        else if (resolvedNamespaceEntry->Count > 0) {

            hostEntry = API_SET_VALUE_ENTRY_V6(ApiSetNamespace,
                resolvedNamespaceEntry,
                0);
        }
        else {
            break;
        }

        if (IS_API_SET_EMPTY_VALUE_ENTRY_V6(hostEntry)) {
            return STATUS_APISET_NOT_HOSTED;
        }

        Output->Length = (USHORT)hostEntry->ValueLength;
        Output->MaximumLength = Output->Length;
        Output->Buffer = API_SET_VALUE_ENTRY_VALUE_V6(ApiSetNamespace, hostEntry);

        resolved = TRUE;

    } while (FALSE);

    return resolved ? STATUS_SUCCESS : STATUS_APISET_NOT_PRESENT;
}

BOOLEAN
NTAPI
ApiSetpValidateVersionSuffix(
    _In_ WCHAR* Suffix,
    _In_ ULONG CharactersCount,
    _Out_opt_ PULONG VersionA,
    _Out_opt_ PULONG VersionB
)
{
    ULONG valueA = 0, valueB = 0;
    ULONG i = 0, digits;

    if (VersionA)
        *VersionA = valueA;
    if (VersionB)
        *VersionB = valueB;

    for (digits = 0; i < CharactersCount && Suffix[i] >= L'0' && Suffix[i] <= L'9'; i++, digits++) {
        if (valueA < 0x0FFFFFFF)
            valueA = valueA * 10 + (ULONG)(Suffix[i] - L'0');
    }
    if (digits == 0 || digits > 9)
        return FALSE;

    if (i == CharactersCount) {
        if (VersionA) 
            *VersionA = valueA;
        if (VersionB) 
            *VersionB = 0;
        return TRUE;
    }

    if (Suffix[i] != L'-')
        return FALSE;

    i++;

    for (digits = 0; i < CharactersCount && Suffix[i] >= L'0' && Suffix[i] <= L'9'; i++, digits++) {
        if (valueB < 0x0FFFFFFF)
            valueB = valueB * 10 + (ULONG)(Suffix[i] - L'0');
    }
    if (digits == 0 || digits > 9 || i != CharactersCount)
        return FALSE;

    if (VersionA) 
        *VersionA = valueA;
    if (VersionB) 
        *VersionB = valueB;
    return TRUE;
}

NTSTATUS
NTAPI
ApiSetpExpandApiSetStemV6(
    _In_ PAPI_SET_NAMESPACE ApiSetNamespace,
    _In_ PCUNICODE_STRING ApiSetNameToResolve,
    _In_opt_ PCUNICODE_STRING ParentName,
    _Out_ PUNICODE_STRING OutputContract,
    _Out_ PUNICODE_STRING OutputHost
)
{
    BOOLEAN resolved = FALSE;
    ULONG requestChars, stemLength, entryIndex, entryNameChars, versionA = 0, versionB = 0;
    ULONG bestVersionA = 0, bestVersionB = 0;
    WCHAR* nameBuffer, * entryName;
    PAPI_SET_NAMESPACE_V6 apiSetNamespaceV6;
    PAPI_SET_NAMESPACE_ENTRY_V6 entry, bestEntry = NULL;
    PAPI_SET_VALUE_ENTRY_V6 hostEntry;

    apiSetNamespaceV6 = (PAPI_SET_NAMESPACE_V6)ApiSetNamespace;

    do {

        if (!ApiSetpValidateNameToResolve(ApiSetNameToResolve))
            break;

        nameBuffer = ApiSetNameToResolve->Buffer;
        requestChars = (ULONG)ApiSetNameToResolve->Length / sizeof(WCHAR);
        stemLength = requestChars;

        //
        // Drop a trailing ".dll" extension if the caller included one.
        //
        if (stemLength > API_SET_DLL_EXT_U_NAME_LENGTH &&
            locase_w(nameBuffer[stemLength - 4]) == L'.' &&
            locase_w(nameBuffer[stemLength - 3]) == L'd' &&
            locase_w(nameBuffer[stemLength - 2]) == L'l' &&
            locase_w(nameBuffer[stemLength - 1]) == L'l')
        {
            stemLength -= API_SET_DLL_EXT_U_NAME_LENGTH;
        }

        //
        // Drop trailing hyphens left over from a partial version reference.
        //
        while (stemLength > 0 && nameBuffer[stemLength - 1] == L'-')
            stemLength--;

        if (stemLength < API_SET_PREFIX_NAME_U_LENGTH + 4)
            break;

        for (entryIndex = 0; entryIndex < apiSetNamespaceV6->Count; entryIndex++) {

            entry = (PAPI_SET_NAMESPACE_ENTRY_V6)RtlOffsetToPointer(ApiSetNamespace,
                apiSetNamespaceV6->NamespaceEntryOffset + (SIZE_T)entryIndex * sizeof(API_SET_NAMESPACE_ENTRY_V6));

            entryNameChars = entry->NameLength / sizeof(WCHAR);
            if (entryNameChars <= stemLength || entryNameChars > 0xFFFF / (ULONG)sizeof(WCHAR))
                continue;

            entryName = API_SET_NAMESPACE_ENTRY_NAME_V6(ApiSetNamespace, entry);

            //
            // The entry must extend the request by a version suffix;
            // prefix comparison is case-insensitive like the exact lookup.
            //
            if (entryName[stemLength] != L'-')
                continue;

            if (0 != gsup.RtlCompareUnicodeStrings(nameBuffer,
                stemLength,
                entryName,
                stemLength,
                TRUE))
            {
                continue;
            }

            if (!ApiSetpValidateVersionSuffix(entryName + stemLength + 1,
                entryNameChars - stemLength - 1,
                &versionA,
                &versionB))
            {
                continue;
            }

            if (bestEntry == NULL ||
                versionA > bestVersionA ||
                (versionA == bestVersionA && versionB > bestVersionB))
            {
                bestVersionA = versionA;
                bestVersionB = versionB;
                bestEntry = entry;
            }
        }

        if (!bestEntry)
            break;

        if (bestEntry->Count > 1 && ParentName) {

            hostEntry = ApiSetpSearchForApiSetHostV6(bestEntry,
                ParentName->Buffer,
                ParentName->Length / sizeof(WCHAR),
                apiSetNamespaceV6);

        }
        else if (bestEntry->Count > 0) {

            hostEntry = API_SET_VALUE_ENTRY_V6(apiSetNamespaceV6,
                bestEntry,
                0);
        }
        else {
            break;
        }

        if (IS_API_SET_EMPTY_VALUE_ENTRY_V6(hostEntry)) {
            return STATUS_APISET_NOT_HOSTED;
        }

        OutputContract->Length = (USHORT)bestEntry->NameLength;
        OutputContract->MaximumLength = OutputContract->Length;
        OutputContract->Buffer = API_SET_NAMESPACE_ENTRY_NAME_V6(ApiSetNamespace, bestEntry);

        OutputHost->Length = (USHORT)hostEntry->ValueLength;
        OutputHost->MaximumLength = OutputHost->Length;
        OutputHost->Buffer = API_SET_VALUE_ENTRY_VALUE_V6(ApiSetNamespace, hostEntry);

        resolved = TRUE;

    } while (FALSE);

    return resolved ? STATUS_SUCCESS : STATUS_APISET_NOT_PRESENT;
}

PAPI_SET_NAMESPACE_ENTRY_V4
NTAPI
ApiSetpSearchForApiSetV4(
    _In_ PVOID Namespace,
    _In_ PCUNICODE_STRING ApiSetNameToResolve
)
{
    LONG result, low, middle, high;
    PAPI_SET_NAMESPACE_ARRAY_V4 namespaceArray;
    PAPI_SET_NAMESPACE_ENTRY_V4 namespaceEntry;
    UNICODE_STRING entryName;

    namespaceArray = (PAPI_SET_NAMESPACE_ARRAY_V4)Namespace;

    low = 0;
    high = (LONG)(namespaceArray->Count - 1);
    while (high >= low) {

        middle = (high + low) >> 1;

        namespaceEntry = API_SET_NAMESPACE_ENTRY_V4(namespaceArray, middle);

        entryName.Length = entryName.MaximumLength = (USHORT)namespaceEntry->NameLength;
        entryName.Buffer = API_SET_NAMESPACE_ENTRY_NAME_V4(namespaceArray, namespaceEntry);

        result = gsup.RtlCompareUnicodeString(ApiSetNameToResolve, &entryName, TRUE);

        if (result < 0) {
            high = middle - 1;
        }
        else if (result > 0) {
            low = middle + 1;
        }
        else {
            return namespaceEntry;
        }
    }

    return NULL;
}

PAPI_SET_VALUE_ENTRY_V4
NTAPI
ApiSetpSearchForApiSetHostV4(
    _In_ PAPI_SET_VALUE_ARRAY_V4 ApiSetValueArray,
    _In_ PCUNICODE_STRING ApiSetNameToResolve,
    _In_ PAPI_SET_NAMESPACE_ARRAY_V4 ApiSetNamespace
)
{
    LONG result, low, middle, high;
    PAPI_SET_VALUE_ENTRY_V4 hostEntry;
    UNICODE_STRING entryName;

    low = 1;
    high = (LONG)(ApiSetValueArray->Count - 1);
    while (high >= low) {
        middle = (high + low) >> 1;

        hostEntry = API_SET_VALUE_ENTRY_V4(ApiSetNamespace, ApiSetValueArray, middle);

        entryName.Length = entryName.MaximumLength = (USHORT)hostEntry->NameLength;
        entryName.Buffer = API_SET_VALUE_ENTRY_NAME_V4(ApiSetNamespace, hostEntry);

        result = gsup.RtlCompareUnicodeString(ApiSetNameToResolve, &entryName, TRUE);

        if (result < 0) {
            high = middle - 1;
        }
        else if (result > 0) {
            low = middle + 1;
        }
        else {
            return hostEntry;
        }
    }

    return NULL;
}

NTSTATUS
NTAPI
ApiSetResolveToHostV4(
    _In_ PAPI_SET_NAMESPACE ApiSetNamespace,
    _In_ PCUNICODE_STRING ApiSetNameToResolve,
    _In_opt_ PCUNICODE_STRING ParentName,
    _Out_ PUNICODE_STRING Output
)
{
    PAPI_SET_NAMESPACE_ARRAY_V4 namespaceArray;
    PAPI_SET_NAMESPACE_ENTRY_V4 namespaceEntry;
    PAPI_SET_VALUE_ARRAY_V4 valueArray;
    PAPI_SET_VALUE_ENTRY_V4 hostEntry;
    UNICODE_STRING nameWithoutExtension;
    USHORT prefixLength = sizeof(ULONGLONG);

    if (!ApiSetpValidateNameToResolve(ApiSetNameToResolve))
        return STATUS_APISET_NOT_PRESENT;

    nameWithoutExtension.Length = ApiSetNameToResolve->Length - prefixLength;
    nameWithoutExtension.MaximumLength = nameWithoutExtension.Length;
    nameWithoutExtension.Buffer = (WCHAR*)((ULONG_PTR)ApiSetNameToResolve->Buffer + prefixLength);

    if (nameWithoutExtension.Length >= prefixLength &&
        nameWithoutExtension.Buffer[(USHORT)(nameWithoutExtension.Length - prefixLength) / sizeof(WCHAR)] == L'.')
    {
        nameWithoutExtension.Length -= prefixLength;
    }

    namespaceArray = (PAPI_SET_NAMESPACE_ARRAY_V4)ApiSetNamespace;
    namespaceEntry = ApiSetpSearchForApiSetV4(namespaceArray, &nameWithoutExtension);
    if (!namespaceEntry)
        return STATUS_APISET_NOT_PRESENT;

    valueArray = API_SET_NAMESPACE_ENTRY_DATA_V4(namespaceArray, namespaceEntry);
    if (valueArray->Count == 0)
        return STATUS_APISET_NOT_PRESENT;

    hostEntry = NULL;

    if (ParentName && valueArray->Count > 1)
        hostEntry = ApiSetpSearchForApiSetHostV4(valueArray, ParentName, namespaceArray);

    if (!hostEntry)
        hostEntry = API_SET_VALUE_ENTRY_V4(namespaceArray, valueArray, 0);

    if (IS_API_SET_EMPTY_VALUE_ENTRY_V4(hostEntry))
        return STATUS_APISET_NOT_HOSTED;

    Output->Length = (USHORT)hostEntry->ValueLength;
    Output->MaximumLength = Output->Length;
    Output->Buffer = API_SET_VALUE_ENTRY_VALUE_V4(namespaceArray, hostEntry);

    return STATUS_SUCCESS;
}

PAPI_SET_VALUE_ENTRY_V2
NTAPI
ApiSetpSearchForApiSetHostV2(
    _In_ PAPI_SET_VALUE_ARRAY_V2 ApiSetValueArray,
    _In_ PCUNICODE_STRING ApiToResolve,
    _In_ PAPI_SET_NAMESPACE ApiSetNamespace
)
{
    LONG low, middle, high, result;
    UNICODE_STRING hostName;
    PAPI_SET_VALUE_ENTRY_V2 valueEntry;

    low = 1;
    high = ApiSetValueArray->Count - 1;

    while (high >= low) {
        middle = (high + low) >> 1;

        valueEntry = &ApiSetValueArray->Array[middle];
        hostName.Length = (USHORT)valueEntry->NameLength;
        hostName.MaximumLength = hostName.Length;
        hostName.Buffer = (WCHAR*)((ULONG_PTR)ApiSetNamespace + valueEntry->NameOffset);

        result = gsup.RtlCompareUnicodeString(ApiToResolve, &hostName, TRUE);

        if (result < 0) {
            high = middle - 1;
        }
        else if (result > 0) {
            low = middle + 1;
        }
        else {
            return valueEntry;
        }
    }

    return NULL;
}

NTSTATUS
NTAPI
ApiSetResolveToHostV2(
    _In_ PAPI_SET_NAMESPACE ApiSetNamespace,
    _In_ PCUNICODE_STRING ApiSetNameToResolve,
    _In_opt_ PCUNICODE_STRING ParentName,
    _Out_ PUNICODE_STRING Output
)
{
    BOOLEAN Resolved = FALSE;
    LONG result, low, middle, high;
    PAPI_SET_NAMESPACE_ARRAY_V2 namespaceArray;
    PAPI_SET_NAMESPACE_ENTRY_V2 namespaceEntry;
    PAPI_SET_VALUE_ARRAY_V2 valueArray;
    PAPI_SET_VALUE_ENTRY_V2 hostEntry;
    UNICODE_STRING namespaceName;
    UNICODE_STRING nameWithoutExtension;
    USHORT prefixLength = sizeof(ULONGLONG);

    do {

        if (!ApiSetpValidateNameToResolve(ApiSetNameToResolve))
            break;

        nameWithoutExtension.Length = ApiSetNameToResolve->Length - prefixLength;
        nameWithoutExtension.MaximumLength = nameWithoutExtension.Length;
        nameWithoutExtension.Buffer = (WCHAR*)((ULONG_PTR)ApiSetNameToResolve->Buffer + prefixLength);

        if (nameWithoutExtension.Length >= prefixLength &&
            nameWithoutExtension.Buffer[(USHORT)(nameWithoutExtension.Length - prefixLength) / sizeof(WCHAR)] == L'.')
        {
            nameWithoutExtension.Length -= prefixLength;
        }

        namespaceArray = (PAPI_SET_NAMESPACE_ARRAY_V2)ApiSetNamespace;
        namespaceEntry = NULL;

        low = 0;
        high = (LONG)(namespaceArray->Count - 1);

        while (high >= low) {

            middle = (low + high) >> 1;
            namespaceEntry = API_SET_NAMESPACE_ENTRY_V2(ApiSetNamespace, middle);
            namespaceName.Length = (USHORT)namespaceEntry->NameLength;
            namespaceName.MaximumLength = namespaceName.Length;
            namespaceName.Buffer = (WCHAR*)((ULONG_PTR)ApiSetNamespace + namespaceEntry->NameOffset);

            result = gsup.RtlCompareUnicodeString(&nameWithoutExtension, &namespaceName, TRUE);

            if (result < 0) {
                high = middle - 1;
            }
            else if (result > 0) {
                low = middle + 1;
            }
            else {
                break;
            }
        }

        if (high < low) {
            break;
        }

        valueArray = (PAPI_SET_VALUE_ARRAY_V2)((ULONG_PTR)ApiSetNamespace + namespaceEntry->DataOffset);

        if (valueArray->Count == 0) // Empty value array — nothing to resolve to.
            break;

        if (valueArray->Count > 1 && ParentName) {

            hostEntry = ApiSetpSearchForApiSetHostV2(valueArray,
                ParentName,
                ApiSetNamespace);
        }
        else {
            hostEntry = NULL;
        }

        if (hostEntry == NULL) {
            hostEntry = valueArray->Array;
        }

        Output->Length = (USHORT)hostEntry->ValueLength;
        Output->MaximumLength = Output->Length;
        Output->Buffer = (WCHAR*)((ULONG_PTR)ApiSetNamespace + hostEntry->ValueOffset);

        Resolved = TRUE;

    } while (FALSE);

    return Resolved ? STATUS_SUCCESS : STATUS_APISET_NOT_PRESENT;
}
