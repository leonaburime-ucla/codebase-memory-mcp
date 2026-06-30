/*
 * mcp_http.h — MCP server over HTTP (Streamable HTTP transport).
 *
 * Provides an alternative to the stdio transport: the MCP server listens
 * on a localhost HTTP port and accepts JSON-RPC requests via POST.
 * This survives client disconnects, works across multiple agent sessions,
 * and eliminates the silent stdio pipe death that plagues long-lived
 * agent connections.
 *
 * Usage:
 *   codebase-memory-mcp --transport http --mcp-port 9751
 *
 * Endpoints:
 *   POST /mcp   — JSON-RPC 2.0 request/response (Content-Type: application/json)
 *   GET  /health — liveness probe (returns 200 OK)
 */
#ifndef CBM_MCP_HTTP_H
#define CBM_MCP_HTTP_H

#include "mcp/mcp.h"

/* Run the MCP server as an HTTP service on the given port.
 * Blocks until shutdown signal. Returns 0 on success, -1 on error. */
int cbm_mcp_http_run(cbm_mcp_server_t *srv, int port);

#endif /* CBM_MCP_HTTP_H */
