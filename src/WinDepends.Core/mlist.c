/*
*  File: mlist.c
*
*  Created on: Nov 08, 2024
*
*  Modified on: Dec 30, 2026
*
*      Project: WinDepends.Core
*
*      Author: WinDepends dev team
*/

#include "global.h"

// Maximum number of chunks passed to a single WSASend call.
#define MLIST_SEND_BATCH 64

/*
* mlist_add
*
* Appends text to the list. Text is packed into the tail node while it fits,
* otherwise a new node is allocated. On failure the list is left unchanged.
*/
BOOL mlist_add(
    _In_ PLIST_ENTRY head,
    _In_ const wchar_t* text,
    _In_ size_t textLength
)
{
    message_node* node;
    size_t messageLength = textLength;
    size_t capacity;

    if (head == NULL || text == NULL)
        return FALSE;

    if (messageLength == 0) {
        if (FAILED(StringCchLength(text, STRSAFE_MAX_CCH, &messageLength)))
            return FALSE;
    }

    if (messageLength >= STRSAFE_MAX_CCH)
        return FALSE;

    // Fast path: append to the tail node (keeping room for the terminator).
    if (!IsListEmpty(head)) {
        node = CONTAINING_RECORD(head->Blink, message_node, ListEntry);
        if (messageLength < node->bufferSize - node->messageLength) {
            memcpy(node->message + node->messageLength, text, messageLength * sizeof(WCHAR));
            node->messageLength += messageLength;
            node->message[node->messageLength] = 0;
            return TRUE;
        }
    }

    node = (message_node*)heap_calloc(NULL, sizeof(message_node));
    if (node == NULL)
        return FALSE;

    // A short first message stays in the node, so small replies need one allocation.
    if (IsListEmpty(head) && messageLength < MLIST_DEFAULT_BUFFER_SIZE) {
        node->message = node->staticBuffer;
        node->bufferSize = MLIST_DEFAULT_BUFFER_SIZE;
        node->isStaticBuffer = TRUE;
    }
    else {
        capacity = messageLength + 1;
        if (capacity < MLIST_CHUNK_SIZE)
            capacity = MLIST_CHUNK_SIZE;

        node->message = (wchar_t*)heap_calloc(NULL, capacity * sizeof(WCHAR));
        if (node->message == NULL) {
            heap_free(NULL, node);
            return FALSE;
        }
        node->bufferSize = capacity;
    }

    memcpy(node->message, text, messageLength * sizeof(WCHAR));
    node->messageLength = messageLength;
    InsertTailList(head, &node->ListEntry);

    return TRUE;
}

// Unlinks and frees nodes from the front of the list until 'stop' is reached.
static void mlist_release_until(
    _Inout_ PLIST_ENTRY head,
    _In_ PLIST_ENTRY stop
)
{
    PLIST_ENTRY entry;
    message_node* node;

    while (head->Flink != stop) {
        entry = head->Flink;
        head->Flink = entry->Flink;
        entry->Flink->Blink = head;

        node = CONTAINING_RECORD(entry, message_node, ListEntry);
        if (!node->isStaticBuffer && node->message)
            heap_free(NULL, node->message);
        heap_free(NULL, node);
    }
}

// Sends every buffer completely, resuming after partial sends.
static BOOL mlist_send_buffers(
    _In_ SOCKET s,
    _Inout_updates_(count) WSABUF* buffers,
    _In_ DWORD count,
    _Inout_ DWORD64* bytesSent
)
{
    DWORD first = 0, sent;

    while (first < count) {

        sent = 0;
        if (WSASend(s, &buffers[first], count - first, &sent, 0, NULL, NULL) == SOCKET_ERROR) {
            if (WSAGetLastError() == WSAEINTR)
                continue;
            return FALSE;
        }

        if (sent == 0)
            return FALSE;

        *bytesSent += sent;

        while (first < count && sent >= buffers[first].len) {
            sent -= buffers[first].len;
            ++first;
        }

        if (first < count) {
            buffers[first].buf += sent;
            buffers[first].len -= sent;
        }
    }

    return TRUE;
}

/*
* mlist_traverse
*
* Sends and/or disposes the list. The list is always empty on return
* for both known actions. Sending performs no memory allocation.
*/
BOOL mlist_traverse(
    _In_ PLIST_ENTRY head,
    _In_ mlist_action action,
    _In_ SOCKET s,
    _In_opt_ pmodule_ctx context
)
{
    WSABUF buffers[MLIST_SEND_BATCH];
    PLIST_ENTRY entry;
    message_node* node;
    DWORD count;
    DWORD64 bytesSent = 0;
    LONG64 ticks = 0;
    LARGE_INTEGER startCount, endCount;
    BOOL enableStats, result = TRUE;

    if (action == mlist_free) {
        mlist_release_until(head, head);
        return TRUE;
    }

    if (action != mlist_send)
        return FALSE;

    enableStats = ((context != NULL) && context->enable_call_stats);
    startCount.QuadPart = 0;

    while (result && !IsListEmpty(head)) {

        count = 0;
        for (entry = head->Flink;
            entry != head && count < MLIST_SEND_BATCH;
            entry = entry->Flink)
        {
            node = CONTAINING_RECORD(entry, message_node, ListEntry);
            if (node->messageLength == 0)
                continue;

            // mlist_add limits length to STRSAFE_MAX_CCH, so this fits in ULONG.
            buffers[count].buf = (CHAR*)node->message;
            buffers[count].len = (ULONG)(node->messageLength * sizeof(WCHAR));
            ++count;
        }

        if (enableStats)
            QueryPerformanceCounter(&startCount);

        result = mlist_send_buffers(s, buffers, count, &bytesSent);

        if (enableStats) {
            QueryPerformanceCounter(&endCount);
            ticks += endCount.QuadPart - startCount.QuadPart;
        }

        mlist_release_until(head, entry);
    }

    // Drop whatever is left after a send failure.
    mlist_release_until(head, head);

    // One reply counts as one send call, however many chunks it has.
    if (enableStats) {
        context->total_bytes_sent += bytesSent;
        context->total_send_calls += 1;
        context->total_time_spent += ticks * 1000000 / gsup.PerformanceFrequency.QuadPart;
    }

    return result;
}

void mlist_append_to_main(
    _In_ PLIST_ENTRY src,
    _In_ PLIST_ENTRY dest
)
{
    PLIST_ENTRY entry, nextEntry;

    for (entry = src->Flink, nextEntry = entry->Flink;
        entry != src;
        entry = nextEntry, nextEntry = entry->Flink)
    {
        InsertTailList(dest, entry);
    }
    InitializeListHead(src);
}

#ifdef _DEBUG
VOID mlist_debug_dump(
    _In_ PLIST_ENTRY head
)
{
    PLIST_ENTRY entry;
    message_node* node;
    SIZE_T totalLen;
    SIZE_T pos;
    SIZE_T len;
    PWCHAR buffer;
    BOOL overflow;

    if (head == NULL) {
        DEBUG_PRINT("mlist_debug_dump: (null)\r\n");
        return;
    }

    if (IsListEmpty(head)) {
        DEBUG_PRINT("mlist_debug_dump: <empty>\r\n");
        return;
    }

    totalLen = 0;
    overflow = FALSE;

    for (entry = head->Flink; entry != head; entry = entry->Flink) {
        node = CONTAINING_RECORD(entry, message_node, ListEntry);
        if (node->message && node->messageLength) {
            if (SIZE_MAX - totalLen <= node->messageLength) {
                overflow = TRUE;
                break;
            }
            totalLen += node->messageLength;
        }
    }

    if (overflow) {
        DEBUG_PRINT("mlist_debug_dump: overflow\r\n");
        return;
    }

    buffer = (PWCHAR)heap_calloc(NULL, (totalLen + 1) * sizeof(WCHAR));
    if (!buffer) {
        DEBUG_PRINT("mlist_debug_dump: alloc failed\r\n");
        return;
    }

    pos = 0;
    for (entry = head->Flink; entry != head; entry = entry->Flink) {
        node = CONTAINING_RECORD(entry, message_node, ListEntry);
        if (node->message && node->messageLength) {
            len = node->messageLength;
            if (pos + len > totalLen) break;
            memcpy(buffer + pos, node->message, len * sizeof(WCHAR));
            pos += len;
        }
    }
    buffer[pos] = 0;

    DEBUG_PRINT("mlist_debug_dump: %ws\r\n", buffer);

    heap_free(NULL, buffer);
}
#endif
