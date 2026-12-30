/*
*  File: test_mlist.c
*
*  Created on: Mar 07, 2025
*
*  Modified on: Dec 30, 2026
*
*      Project: WinDepends.Core
*
*      Author: WinDepends dev team
* 
*  Standalone unit tests for mlist implementation
* 
*/

#include "tests.h"

SUP_CONTEXT gsup;

#pragma warning(push)
#pragma warning(disable: 6387)

static int g_liveBase;
#define NO_LEAKS() (g_live == g_liveBase)

#define CHECK(x) do { if (!(x)) { printf("FAIL line %d: %s\n", __LINE__, #x); ++g_failures; } } while (0)

#define BIG_CCH (MLIST_CHUNK_SIZE * 3)
#define STREAM_CCH 600000 /* more than one WSASend batch */

static wchar_t g_big[BIG_CCH + 1];
static wchar_t g_expect[STREAM_CCH + BIG_CCH];
static char g_received[sizeof(g_expect)];

static size_t node_count(PLIST_ENTRY head)
{
    PLIST_ENTRY e;
    size_t n = 0;
    for (e = head->Flink; e != head; e = e->Flink) ++n;
    return n;
}

static size_t flatten(PLIST_ENTRY head, wchar_t* out)
{
    PLIST_ENTRY e;
    size_t n = 0;
    for (e = head->Flink; e != head; e = e->Flink) {
        message_node* node = CONTAINING_RECORD(e, message_node, ListEntry);
        CHECK(node->message[node->messageLength] == 0);
        CHECK(node->messageLength < node->bufferSize);
        memcpy(out + n, node->message, node->messageLength * sizeof(wchar_t));
        n += node->messageLength;
    }
    return n;
}

static void test_packing_and_boundaries(void)
{
    LIST_ENTRY head;
    wchar_t out[1024];
    size_t i;

    InitializeListHead(&head);
    for (i = 0; i < 100; ++i)
        CHECK(mlist_add(&head, L",", 1));
    CHECK(node_count(&head) == 1);
    CHECK(flatten(&head, out) == 100);

    /* Fills the static buffer exactly, leaving room for the terminator. */
    CHECK(mlist_add(&head, g_big, MLIST_DEFAULT_BUFFER_SIZE - 101));
    CHECK(node_count(&head) == 1);
    CHECK(mlist_add(&head, L"x", 1));
    CHECK(node_count(&head) == 2);

    mlist_traverse(&head, mlist_free, INVALID_SOCKET, NULL);
    CHECK(IsListEmpty(&head) && NO_LEAKS());

    CHECK(mlist_add(&head, g_big, BIG_CCH));
    CHECK(node_count(&head) == 1);
    mlist_traverse(&head, mlist_free, INVALID_SOCKET, NULL);
    CHECK(NO_LEAKS());
}

static void test_arguments_and_allocation_failure(void)
{
    LIST_ENTRY head;
    wchar_t out[64];
    int fail;

    InitializeListHead(&head);
    CHECK(!mlist_add(NULL, L"test", 4));
    CHECK(!mlist_add(&head, NULL, 4));
    CHECK(mlist_add(&head, L"abc", 0));
    CHECK(flatten(&head, out) == 3);

    /* Fail the node allocation, then the chunk allocation. */
    for (fail = 1; fail <= 2; ++fail) {
        g_allocs = 0;
        g_failAt = fail;
        CHECK(!mlist_add(&head, g_big, BIG_CCH));
        CHECK(node_count(&head) == 1 && flatten(&head, out) == 3);
    }
    g_failAt = 0;

    mlist_traverse(&head, mlist_free, INVALID_SOCKET, NULL);
    CHECK(NO_LEAKS());
}

typedef struct { SOCKET s; size_t total; } reader_ctx;

static DWORD WINAPI reader(LPVOID param)
{
    reader_ctx* r = (reader_ctx*)param;
    int n;
    while (r->total < sizeof(g_received) &&
        (n = recv(r->s, g_received + r->total, (int)(sizeof(g_received) - r->total), 0)) > 0)
    {
        r->total += n;
    }
    return 0;
}

static void connect_pair(SOCKET* client, SOCKET* server)
{
    SOCKET l = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    struct sockaddr_in a = { 0 };
    int len = sizeof(a);

    a.sin_family = AF_INET;
    a.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    CHECK(bind(l, (struct sockaddr*)&a, sizeof(a)) == 0);
    CHECK(listen(l, 1) == 0);
    CHECK(getsockname(l, (struct sockaddr*)&a, &len) == 0);
    *client = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    CHECK(connect(*client, (struct sockaddr*)&a, sizeof(a)) == 0);
    *server = accept(l, NULL, NULL);
    CHECK(*server != INVALID_SOCKET);
    closesocket(l);
}

static void test_splice_and_send(void)
{
    LIST_ENTRY head, part;
    SOCKET client, server;
    module_ctx ctx = { 0 };
    reader_ctx r = { 0 };
    HANDLE thread;
    size_t expect = 0, i;

    InitializeListHead(&head);
    InitializeListHead(&part);

    CHECK(mlist_add(&head, L"[", 1));
    for (i = 0; expect + 1000 < STREAM_CCH; ++i) {
        size_t len = 1 + (i * 37) % 999;
        CHECK(mlist_add(&part, g_big + i % 26, len));
        expect += len;
    }
    CHECK(mlist_add(&part, g_big, BIG_CCH));
    mlist_append_to_main(&part, &head);
    CHECK(IsListEmpty(&part));
    CHECK(mlist_add(&head, L"]\r\n", 3));
    CHECK(node_count(&head) > 64);
    expect = flatten(&head, g_expect);

    connect_pair(&client, &server);
    r.s = client;
    thread = CreateThread(NULL, 0, reader, &r, 0, NULL);
    CHECK(thread != NULL);

    ctx.enable_call_stats = TRUE;
    CHECK(mlist_traverse(&head, mlist_send, server, &ctx));
    closesocket(server);
    WaitForSingleObject(thread, INFINITE);
    CloseHandle(thread);
    closesocket(client);

    CHECK(r.total == expect * sizeof(wchar_t));
    CHECK(memcmp(g_received, g_expect, r.total) == 0);
    CHECK(ctx.total_send_calls == 1);
    CHECK(ctx.total_bytes_sent == r.total);
    CHECK(IsListEmpty(&head) && NO_LEAKS());
}

static void test_send_failure(void)
{
    LIST_ENTRY head;
    module_ctx ctx = { 0 };
    int i;

    InitializeListHead(&head);
    for (i = 0; i < 100; ++i)
        CHECK(mlist_add(&head, g_big, BIG_CCH));

    ctx.enable_call_stats = TRUE;
    CHECK(!mlist_traverse(&head, mlist_send, INVALID_SOCKET, &ctx));
    CHECK(ctx.total_send_calls == 1 && ctx.total_bytes_sent == 0);
    CHECK(IsListEmpty(&head) && NO_LEAKS());
}

int test_mlist(void)
{
    WSADATA wsa;
    size_t i;

    if (WSAStartup(MAKEWORD(2, 2), &wsa) != 0)
        return 1;
    QueryPerformanceFrequency(&gsup.PerformanceFrequency);
    for (i = 0; i < BIG_CCH; ++i)
        g_big[i] = (wchar_t)(L'a' + i % 26);

    g_liveBase = g_live;
    test_packing_and_boundaries();
    test_arguments_and_allocation_failure();
    test_splice_and_send();
    test_send_failure();

    WSACleanup();
    printf(g_failures ? "%d check(s) failed.\n" : "All mlist tests passed.\n", g_failures);
    return g_failures != 0;
}

#pragma warning(pop)
