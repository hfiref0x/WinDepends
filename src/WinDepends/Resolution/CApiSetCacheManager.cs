/*******************************************************************************
*
*  (C) COPYRIGHT AUTHORS, 2024 - 2027
*
*  TITLE:       CAPISETCACHEMANAGER.CS
*
*  VERSION:     1.01
*
*  DATE:        23 Dec 2026
*
* THIS CODE AND INFORMATION IS PROVIDED "AS IS" WITHOUT WARRANTY OF
* ANY KIND, EITHER EXPRESSED OR IMPLIED, INCLUDING BUT NOT LIMITED
* TO THE IMPLIED WARRANTIES OF MERCHANTABILITY AND/OR FITNESS FOR A
* PARTICULAR PURPOSE.
*
*******************************************************************************/
using System.Collections.Concurrent;

namespace WinDepends;

static class CApiSetCacheManager
{
    private struct ApiSetItem
    {
        public string ResolvedName;
        public string ContractName;
    }

    static readonly ConcurrentDictionary<string, ApiSetItem> apiSetCache = new(StringComparer.OrdinalIgnoreCase);

    public static void AddApiSet(string apiSetName, string resolvedName, string contractName = null)
    {
        var item = new ApiSetItem { ResolvedName = resolvedName, ContractName = contractName };
        apiSetCache.AddOrUpdate(apiSetName, item, (key, oldValue) => item);
    }

    public static bool TryGetResolvedApiSet(string apiSetName, out string resolvedName, out string contractName)
    {
        if (apiSetCache.TryGetValue(apiSetName, out var item) && !string.IsNullOrEmpty(item.ResolvedName))
        {
            resolvedName = item.ResolvedName;
            contractName = item.ContractName;
            return true;
        }

        resolvedName = null;
        contractName = null;
        return false;
    }

    public static void ClearCache()
    {
        apiSetCache.Clear();
    }
}
