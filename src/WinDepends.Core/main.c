/*
*  File: main.c
*
*  Created on: Jul 8, 2024
*
*  Modified on: Dec 25, 2026
*
*      Project: WinDepends.Core
*
*      Author: WinDepends dev team
*/

#include "global.h"

#define cmd_debug_log   L"cmd %s, param: %s\r\n"

typedef struct _SERVER_CONTEXT {
    volatile LONG threads;
    volatile LONG64 sockets_created;
    volatile LONG64 sockets_closed;
    volatile LONG shutdown;
    SOCKET app_socket;
} SERVER_CONTEXT, * PSERVER_CONTEXT;

typedef struct _CLIENT_THREAD_PARAM {
    SOCKET client_socket;
    PSERVER_CONTEXT server_ctx;
} CLIENT_THREAD_PARAM, * PCLIENT_THREAD_PARAM;

/*
* recvcmd
*
* Purpose:
*
* Receive and parse command from client socket.
*
*/
int recvcmd(
    _In_ SOCKET s,
    _Out_writes_bytes_(buffer_size) char* buffer,
    _In_ int buffer_size
)
{
    int l, p = 0, wp;
    wchar_t* ubuf, prev;

    memset(buffer, 0, buffer_size);

    while (buffer_size > 0)
    {
        l = recv(s, buffer + p, buffer_size, 0);
        if (l <= 0)
            return 0;

        buffer_size -= l;
        p += l;

        if ((p >= MIN_WCHAR_CMD_BYTES) && ((p & 1) == 0))
        {
            wp = 0;
            prev = L'\0';
            ubuf = (wchar_t*)buffer;
            while ((int)(wp * sizeof(wchar_t)) < p)
            {
                if ((*ubuf == L'\n') && (prev == L'\r'))
                {
                    ubuf[-1] = L'\0';
                    return 1;
                }
                prev = *ubuf;
                ++ubuf;
                ++wp;
            }
        }
    }

    return 0;
}

/*
* server_shutdown
*
* Purpose:
*
* Signal server shutdown and close listening socket.
*
*/
VOID server_shutdown(
    _Inout_ PSERVER_CONTEXT ctx
)
{
    InterlockedExchange(&ctx->shutdown, 1);

    if (ctx->app_socket != INVALID_SOCKET) {
        closesocket(ctx->app_socket);
        ctx->app_socket = INVALID_SOCKET;
    }
}

/*
* client_thread
*
* Purpose:
*
* Client connection handler thread.
*
*/
DWORD WINAPI client_thread(
    _In_ LPVOID param
)
{
    int         rcv_buffer_size = (sizeof(wchar_t) * 65536) + 4096;
    wchar_t* rcvbuf = NULL, * cmd, * params;
    HANDLE      hheap = NULL;
    WCHAR       hello_msg[200];

    // Variable used to hold module context data.
    module_ctx* pmctx = NULL;

    SOCKET s;
    PSERVER_CONTEXT server_ctx;
    PCLIENT_THREAD_PARAM thread_param;

    thread_param = (PCLIENT_THREAD_PARAM)param;
    s = thread_param->client_socket;
    server_ctx = thread_param->server_ctx;
    heap_free(NULL, thread_param);

    StringCchPrintf(hello_msg,
        ARRAYSIZE(hello_msg),
        L"WinDepends.Core %u.%u.%u.%u built at %S\r\n",
        WINDEPENDS_SERVER_MAJOR_VERSION,
        WINDEPENDS_SERVER_MINOR_VERSION,
        WINDEPENDS_SERVER_REVISION,
        WINDEPENDS_SERVER_BUILD,
        __TIMESTAMP__);

    sendstring_plaintext_no_track(s, hello_msg);

    while (s != INVALID_SOCKET) {
        hheap = HeapCreate(0, (SIZE_T)(256 * 1024), 0);
        if (!hheap)
            break;

        rcvbuf = HeapAlloc(hheap, 0, rcv_buffer_size);
        while (rcvbuf)
        {
            if (!recvcmd(s, (char*)rcvbuf, rcv_buffer_size))
                break;

            cmd = rcvbuf;
            while ((*cmd != L'\0') && (is_ascii_alpha_w(*cmd) == 0))
                ++cmd;

            params = cmd;
            while ((*params != L'\0') && (*params != L' '))
                ++params;

            if (*params != L'\0') {
                *params++ = L'\0';
                while (*params == L' ')
                    ++params;
            }

            if (*params == L'\0')
                params = NULL;

            wprintf(cmd_debug_log, cmd, (params == NULL) ? L"no params" : params);

            switch (get_command_entry(cmd)) {

                //
                // Open module file for analysis and allocate designated context.
                //
            case ce_open:
                if (params != NULL) {
                    //
                    // Release previous context if any.
                    //
                    if (pmctx != NULL)
                        cmd_close(pmctx);
                    pmctx = cmd_open(s, params);
                }
                else {
                    //
                    // This call expects parameters to be non null, report invalid parameters to the client.
                    //
                    sendstring_plaintext_no_track(s, WDEP_STATUS_400);
                }
                break;

                //
                // Close module file and deallocate module context.
                //
            case ce_close:
                if (pmctx) {
                    cmd_close(pmctx);
                    pmctx = NULL;
                }
                else {
                    sendstring_plaintext_no_track(s, WDEP_STATUS_501);
                }
                break;

                //
                // Get module PE headers.
                //
            case ce_headers:
                get_headers(s, pmctx);
                break;

                //
                // Get module imports.
                //
            case ce_imports:
                get_imports(s, pmctx);
                break;

                //
                // Get module exports.
                //
            case ce_exports:
                get_exports(s, pmctx);
                break;

                //
                // Return analysis call stats.
                //
            case ce_callstats:
                cmd_callstats(s, pmctx);
                break;

                //
                // Server shutdown.
                //
            case ce_shutdown:
                server_shutdown(server_ctx);
                break;

                //
                // Exit current client thread.
                //
            case ce_exit:
                goto recv_loop_end;
                break;

                //
                // Query known dlls lists.
                //
            case ce_knowndlls:
                cmd_query_knowndlls_list(s, params);
                break;

                //
                // Retrieve apiset namespace information.
                //
            case ce_apisetnsinfo:
                cmd_apisetnamespace_info(s, params);
                break;

                //
                // Resolve apiset contract filename.
                //
            case ce_apisetresolve:
                if (params != NULL) {
                    if (pmctx != NULL) {
                        cmd_resolve_apiset_name(s, params, pmctx);
                    }
                    else {
                        sendstring_plaintext_no_track(s, WDEP_STATUS_501);
                    }
                }
                else {
                    sendstring_plaintext_no_track(s, WDEP_STATUS_400);
                }
                break;

                //
                // Select source of apiset map (peb or file).
                //
            case ce_apisetmapsrc:
                cmd_set_apisetmap_src(s, params);
                break;

                //
                // Unknown command handler.
                //
            case ce_unknown:
            default:
                cmd_unknown_command(s);
                break;
            }

        }

    recv_loop_end:

        break;
    };

    if (rcvbuf)
        HeapFree(hheap, 0, rcvbuf);

    if (hheap)
        HeapDestroy(hheap);

    if (pmctx) {
        cmd_close(pmctx);
    }

    closesocket(s);
    InterlockedIncrement64(&server_ctx->sockets_closed);
    InterlockedDecrement(&server_ctx->threads);

    printf("MAIN LOOP stats: threads=%i, max_users=%i, sockets_created=%lli, sockets_closed=%lli\r\n",
        InterlockedCompareExchange(&server_ctx->threads, 0, 0),
        APP_MAXUSERS,
        InterlockedCompareExchange64(&server_ctx->sockets_created, 0, 0),
        InterlockedCompareExchange64(&server_ctx->sockets_closed, 0, 0)
    );

    return 0;
}

/*
* socket_set_keepalive
*
* Purpose:
*
* Configure TCP keepalive settings for client socket.
*
*/
void socket_set_keepalive(
    _In_ SOCKET s
)
{
    int opt;
    DWORD bytesReturned;
    struct tcp_keepalive keepalive;
    int e;

    opt = 1;
    if (setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, (const char*)&opt, sizeof(opt)) != 0)
    {
        printf("SO_KEEPALIVE set failed.\r\n");
        return;
    }

    keepalive.onoff = 1;
    keepalive.keepalivetime = 16000;      /* 16 seconds idle */
    keepalive.keepaliveinterval = 16000;  /* 16 seconds between probes */

    e = WSAIoctl(s,
        SIO_KEEPALIVE_VALS,
        &keepalive,
        sizeof(keepalive),
        NULL,
        0,
        &bytesReturned,
        NULL,
        NULL);

    if (e == SOCKET_ERROR) {
        printf("SIO_KEEPALIVE_VALS set failed.\r\n");
    }
}

/*
* connect_loop
*
* Purpose:
*
* Accept incoming client connections and spawn handler threads.
*
*/
void connect_loop(
    _Inout_ PSERVER_CONTEXT ctx
)
{
    DWORD tid;
    HANDLE client_handle = NULL;
    int inaddr_size;
    LONG activeCount;
    SOCKET client_socket = 0;
    struct sockaddr_in client_saddr = { 0 };
    PCLIENT_THREAD_PARAM thread_param;

    while ((ctx->app_socket != INVALID_SOCKET) &&
        (InterlockedCompareExchange(&ctx->shutdown, 0, 0) == 0)) {

        memset(&client_saddr, 0, sizeof(client_saddr));
        inaddr_size = sizeof(client_saddr);
        client_socket = accept(ctx->app_socket, (struct sockaddr*)&client_saddr, &inaddr_size);
        if (client_socket == INVALID_SOCKET) {
            //
            // Log the WSA error and sleep briefly before retrying.
            //
            printf("accept failed, WSA error %d\r\n", WSAGetLastError());
            if (InterlockedCompareExchange(&ctx->shutdown, 0, 0) == 0)
                Sleep(50);
            continue;
        }

        InterlockedIncrement64(&ctx->sockets_created);
        //
        // Reserve a client slot before creating the worker. The reservation
        // prevents concurrent accepts from exceeding APP_MAXUSERS.
        //
        activeCount = InterlockedIncrement(&ctx->threads);
        if (activeCount > APP_MAXUSERS) {
            InterlockedDecrement(&ctx->threads);
            printf("Maximum allowed clients connected.\r\n");
            closesocket(client_socket);
            InterlockedIncrement64(&ctx->sockets_closed);
        }
        else {
            thread_param = (PCLIENT_THREAD_PARAM)heap_calloc(
                NULL, sizeof(CLIENT_THREAD_PARAM));

            if (thread_param) {
                thread_param->client_socket = client_socket;
                thread_param->server_ctx = ctx;

                if (APP_KEEPALIVE)
                    socket_set_keepalive(client_socket);

                client_handle = CreateThread(NULL, 0, client_thread,
                    thread_param, 0, &tid);
                if (client_handle) {
                    CloseHandle(client_handle);
                    // The worker owns the slot and releases it on exit.
                }
                else {
                    printf("Error starting client thread.\r\n");
                    heap_free(NULL, thread_param);
                    closesocket(client_socket);
                    InterlockedIncrement64(&ctx->sockets_closed);
                    InterlockedDecrement(&ctx->threads);
                }
            }
            else {
                closesocket(client_socket);
                InterlockedIncrement64(&ctx->sockets_closed);
                InterlockedDecrement(&ctx->threads);
            }
        }

        printf("MAIN LOOP stats: threads=%i, max_users=%i, sockets_created=%lli, sockets_closed=%lli\r\n",
            InterlockedCompareExchange(&ctx->threads, 0, 0),
            APP_MAXUSERS,
            InterlockedCompareExchange64(&ctx->sockets_created, 0, 0),
            InterlockedCompareExchange64(&ctx->sockets_closed, 0, 0)
        );
    }
}

/*
* server_watchdog_thread
*
* Purpose:
*
* Monitor server activity and initiate shutdown if idle timeout expires.
*
*/
DWORD WINAPI server_watchdog_thread(
    _In_ PVOID parameter
)
{
    INT timeout;
    PSERVER_CONTEXT ctx;

    ctx = (PSERVER_CONTEXT)parameter;

#ifdef _DEBUG
    timeout = 60;
#else
    timeout = 10;
#endif

    do {

        Sleep(1000);

        if (InterlockedCompareExchange(&ctx->threads, 0, 0) == 0) {

            --timeout;
            printf("waiting for clients, timeout %i\r\n", timeout);

            if (timeout == 0) {
                server_shutdown(ctx);
                break;
            }
        }
        else {
#ifdef _DEBUG
            timeout = 60;
#else
            timeout = 10;
#endif
        }

    } while (TRUE);

    return 0;
}

#if defined _DEBUG || defined _CONSOLE
void main()
{
#else
int CALLBACK WinMain(
    _In_ HINSTANCE hInstance,
    _In_opt_ HINSTANCE hPrevInstance,
    _In_ LPSTR     lpCmdLine,
    _In_ int       nCmdShow
)
{
    UNREFERENCED_PARAMETER(hInstance);
    UNREFERENCED_PARAMETER(hPrevInstance);
    UNREFERENCED_PARAMETER(lpCmdLine);
    UNREFERENCED_PARAMETER(nCmdShow);
#endif
    HANDLE th;
    DWORD tid, error_code = ERROR_SUCCESS;
    WORD wVersionRequested;
    WSADATA wsadat = { 0 };
    int wsaerr, e;
    BOOL opt;
    struct sockaddr_in app_saddr = { 0 };
    u_short server_port;
    SERVER_CONTEXT server_ctx;

#ifdef _CONSOLE
    printf("Starting WinDepends.Core, verbose mode\r\n");
#else
    printf("Starting WinDepends.Core . . .\r\n");
#endif

    RtlSecureZeroMemory(&server_ctx, sizeof(SERVER_CONTEXT));
    server_ctx.app_socket = INVALID_SOCKET;

    utils_init();

    // Run tests only after all ntdll API resolved.
#ifdef _DEBUG
    test_api_set();
    test_mlist();
#endif

    if (!select_server_port(&server_port)) {
        printf("Invalid server port. Expected an integer from 1 to 65535.\r\n");
        ExitProcess(SERVER_ERROR_INVALIDPORT);
    }

    th = CreateThread(NULL, 0, (LPTHREAD_START_ROUTINE)server_watchdog_thread, &server_ctx, 0, &tid);
    if (th) {
        CloseHandle(th);
        th = NULL;
    }
    else {
        printf("Error starting server watchdog.\r\n");
    }

    wVersionRequested = MAKEWORD(2, 2);
    wsaerr = WSAStartup(wVersionRequested, &wsadat);
    if (wsaerr != 0)
    {
        printf("Failed to initialize Winsock.\r\n");
        ExitProcess(SERVER_ERROR_WSASTARTUP);
    }

    server_ctx.app_socket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (server_ctx.app_socket == INVALID_SOCKET)
        printf("Socket create error.\r\n");

    while (server_ctx.app_socket != INVALID_SOCKET)
    {
        opt = 1;
        e = setsockopt(server_ctx.app_socket, SOL_SOCKET, SO_REUSEADDR, (const char*)&opt, sizeof(opt));
        if (e != 0) {
            printf("Socket init error.\r\n");
            error_code = SERVER_ERROR_SOCKETINIT;
            break;
        }

        app_saddr.sin_family = AF_INET;
        app_saddr.sin_port = htons(server_port);
        e = inet_pton(AF_INET, APP_ADDR, &app_saddr.sin_addr);
        if (e != 1) {
            printf("Invalid IP address.\r\n");
            error_code = SERVER_ERROR_INVALIDIP;
            break;
        }

        e = bind(server_ctx.app_socket, (const struct sockaddr*)&app_saddr, sizeof(app_saddr));
        if (e != 0) {
            printf("Failed to start server. Can not bind to address.\r\n");
            error_code = SERVER_ERROR_BIND;
            break;
        }

        e = listen(server_ctx.app_socket, SOMAXCONN);
        if (e != 0) {
            printf("Unable to listen socket.\r\n");
            error_code = SERVER_ERROR_LISTEN;
            break;
        }

        connect_loop(&server_ctx);

        break;
    }

    if (server_ctx.app_socket != INVALID_SOCKET)
        closesocket(server_ctx.app_socket);

    printf("Goodbye!\r\n");
    WSACleanup();
    ExitProcess(error_code);
}
