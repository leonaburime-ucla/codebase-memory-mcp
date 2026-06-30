/*
 * mcp_http.c — MCP server over HTTP (Streamable HTTP transport).
 *
 * Implements a minimal HTTP/1.1 server that accepts JSON-RPC 2.0 requests
 * on POST /mcp and dispatches them through the existing cbm_mcp_server_handle()
 * function. This is the same dispatch path used by the stdio transport —
 * identical semantics, different wire protocol.
 *
 * Uses the project's existing httpd transport layer (httpd.h) for socket
 * handling, request parsing, and response formatting.
 */
#include "mcp/mcp_http.h"
#include "ui/httpd.h"
#include "foundation/log.h"
#include "foundation/constants.h"

#include <stdatomic.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <signal.h>
#include <time.h>

#ifdef _WIN32
#include <windows.h>
#else
#include <unistd.h>
#endif

/* Accept timeout: check for shutdown every 500ms */
#define MCP_HTTP_ACCEPT_TIMEOUT_MS 500

/* Idle store eviction interval (same as stdio transport) */
#define MCP_HTTP_IDLE_TIMEOUT_S 60

/* Shutdown flag — set by signal handler */
static volatile atomic_int g_mcp_http_shutdown = 0;

static void mcp_http_signal(int sig) {
    (void)sig;
    atomic_store(&g_mcp_http_shutdown, 1);
}

/* CORS headers for localhost-only access */
static const char *MCP_CORS_JSON =
    "Content-Type: application/json\r\n"
    "Access-Control-Allow-Origin: *\r\n"
    "Access-Control-Allow-Methods: POST, GET, OPTIONS\r\n"
    "Access-Control-Allow-Headers: Content-Type\r\n";

static const char *MCP_CORS =
    "Access-Control-Allow-Origin: *\r\n"
    "Access-Control-Allow-Methods: POST, GET, OPTIONS\r\n"
    "Access-Control-Allow-Headers: Content-Type\r\n";

static void handle_mcp_request(cbm_http_conn_t *c, const cbm_http_req_t *req,
                               cbm_mcp_server_t *srv) {
    if (req->body_len == 0 || !req->body) {
        cbm_http_replyf(c, 400, MCP_CORS_JSON,
                        "{\"jsonrpc\":\"2.0\",\"error\":{\"code\":-32600,"
                        "\"message\":\"empty request body\"},\"id\":null}");
        return;
    }

    char *response = cbm_mcp_server_handle(srv, req->body);

    if (response) {
        cbm_http_replyf(c, 200, MCP_CORS_JSON, "%s", response);
        free(response);
    } else {
        /* Notification — no response body per JSON-RPC 2.0 spec */
        cbm_http_replyf(c, 202, MCP_CORS, "%s", "");
    }
}

static void handle_health(cbm_http_conn_t *c) {
    cbm_http_replyf(c, 200, MCP_CORS_JSON,
                    "{\"status\":\"ok\",\"transport\":\"http\"}");
}

static void dispatch(cbm_http_conn_t *c, const cbm_http_req_t *req,
                     cbm_mcp_server_t *srv) {
    bool is_post = strcmp(req->method, "POST") == 0;
    bool is_get = strcmp(req->method, "GET") == 0;

    /* OPTIONS preflight */
    if (strcmp(req->method, "OPTIONS") == 0) {
        cbm_http_replyf(c, 204, MCP_CORS, "%s", "");
        return;
    }

    /* POST /mcp — JSON-RPC dispatch */
    if (is_post && (cbm_http_path_match(req->path, "/mcp") ||
                    cbm_http_path_match(req->path, "/"))) {
        handle_mcp_request(c, req, srv);
        return;
    }

    /* GET /health — liveness probe */
    if (is_get && cbm_http_path_match(req->path, "/health")) {
        handle_health(c);
        return;
    }

    /* GET / — discovery (returns server info) */
    if (is_get && cbm_http_path_match(req->path, "/")) {
        cbm_http_replyf(c, 200, MCP_CORS_JSON,
                        "{\"name\":\"codebase-memory-mcp\","
                        "\"transport\":\"http\","
                        "\"endpoints\":{\"mcp\":\"/mcp\",\"health\":\"/health\"}}");
        return;
    }

    /* 404 */
    cbm_http_replyf(c, 404, MCP_CORS_JSON,
                    "{\"error\":\"not found\",\"hint\":\"POST /mcp for JSON-RPC\"}");
}

int cbm_mcp_http_run(cbm_mcp_server_t *srv, int port) {
    if (!srv || port <= 0 || port > 65535) {
        return -1;
    }

    cbm_httpd_t *httpd = cbm_httpd_listen(port);
    if (!httpd) {
        (void)fprintf(stderr,
                      "codebase-memory-mcp: failed to bind port %d "
                      "(is another instance running?)\n",
                      port);
        return -1;
    }

    int bound_port = cbm_httpd_port(httpd);
    (void)fprintf(stderr,
                  "codebase-memory-mcp: MCP HTTP transport listening on "
                  "http://127.0.0.1:%d/mcp\n",
                  bound_port);
    cbm_log_info("mcp.http.start", "port", NULL);

    /* Install signal handlers for graceful shutdown */
    signal(SIGTERM, mcp_http_signal);
    signal(SIGINT, mcp_http_signal);

    time_t last_evict = 0;

    while (!atomic_load(&g_mcp_http_shutdown)) {
        cbm_http_conn_t *c = cbm_httpd_accept(httpd, MCP_HTTP_ACCEPT_TIMEOUT_MS);

        /* Periodic idle store eviction */
        time_t now = time(NULL);
        if (now - last_evict >= MCP_HTTP_IDLE_TIMEOUT_S) {
            cbm_mcp_server_evict_idle(srv, MCP_HTTP_IDLE_TIMEOUT_S);
            last_evict = now;
        }

        if (!c) {
            continue; /* timeout, loop back */
        }

        cbm_http_req_t req = {0};
        int parse_err = cbm_httpd_read_request(c, &req);
        if (parse_err > 0) {
            cbm_http_replyf(c, parse_err, "", "");
        } else if (parse_err == 0) {
            dispatch(c, &req, srv);
        }

        cbm_http_req_free(&req);
        cbm_httpd_conn_close(c);
    }

    (void)fprintf(stderr, "codebase-memory-mcp: HTTP transport shutting down\n");
    cbm_log_info("mcp.http.stop");
    cbm_httpd_close(httpd);
    return 0;
}
