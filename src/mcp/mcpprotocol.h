#pragma once

#include <QJsonArray>
#include <QJsonObject>
#include <QJsonValue>
#include <QSet>
#include <QString>

#include <cstdio>
#include <functional>

// Pure JSON-RPC 2.0 protocol layer for Clothbound's local stdio MCP server:
// bounded NUL-safe framing, response/error builders, tool & resource schemas,
// untrusted-content boundary formatting, and stderr log routing.
namespace McpProtocol {

inline constexpr int kErrParse = -32700;
inline constexpr int kErrInvalidRequest = -32600;
inline constexpr int kErrMethodNotFound = -32601;
inline constexpr int kErrInvalidParams = -32602;
inline constexpr int kErrMcpDisabled = -32001;
inline constexpr int kErrResourceNotFound = -32002;

inline constexpr int kDefaultReadMaxChars = 8000;
inline constexpr int kMinReadMaxChars = 100;
inline constexpr int kHardCapReadMaxChars = 24000;
inline constexpr qsizetype kMaxStdioFrameBytes = 2 * 1024 * 1024;
inline constexpr int kMaxBatchItems = 128;

// Routes all Qt debug/info/warning/critical/fatal logs to stderr so stdout
// carries exclusively newline-delimited JSON-RPC 2.0 frames.
void installStderrMessageHandler();

QJsonObject jsonRpcResult(const QJsonValue &id, const QJsonObject &result);
QJsonObject jsonRpcError(const QJsonValue &id, int code, const QString &message);

// Wraps untrusted book/library text in explicit prompt-injection boundary markers,
// neutralizing any literal closing marker embedded in the text.
QString wrapUntrustedData(const QString &data);

QJsonObject toolSuccess(const QString &text, const QJsonObject &structured);
QJsonObject toolSuccessJson(const QJsonObject &payload);
QJsonObject toolSuccessUntrustedJson(const QJsonObject &payload);
QJsonObject toolError(const QString &message);
QJsonObject readOnlyAnnotations();

// Strict JSON-RPC 2.0 / MCP request ID validator: accepts only string or exact finite integer
// (rejects null, bool, fractional numbers, NaN/Inf, arrays, objects, and undefined).
bool isValidRequestId(const QJsonValue &id);

// Strict integer parameter reader (rejects null, non-numbers, NaN/Inf, fractions, overflow).
bool readOptionalInt(const QJsonObject &obj, const QString &key, int *valueOut, bool *presentOut = nullptr);

// Strict string parameter reader (rejects null and non-string JSON values when present).
bool readOptionalString(const QJsonObject &obj, const QString &key, QString *valueOut, bool *presentOut = nullptr);

// Enforces schema `additionalProperties: false`: returns true if `obj` contains any key not in `allowed`.
bool hasUnknownKeys(const QJsonObject &obj, const QSet<QString> &allowed, QString *unknownKeyOut = nullptr);

// MCP protocol handshake & schema builders.
QString negotiateProtocolVersion(const QString &requested);
QJsonObject buildInitializeResult(const QString &protocolVersion, const QString &serverVersion);
QJsonArray buildToolDefinitions();
QJsonArray buildResourceTemplates();

// Runs a bounded, NUL-safe newline-delimited JSON-RPC 2.0 stdio loop.
void runStdioLoop(std::FILE *in,
                  std::FILE *out,
                  const std::function<QJsonObject(const QJsonObject &)> &handler,
                  qsizetype maxFrameBytes = kMaxStdioFrameBytes);

}  // namespace McpProtocol
