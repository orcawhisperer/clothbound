#include "ai/sseparser.h"

namespace {
constexpr char kUtf8Bom[3] = {'\xEF', '\xBB', '\xBF'};

bool isBomPrefix(const QByteArray &bytes) {
    if (bytes.size() > 3)
        return false;
    for (qsizetype i = 0; i < bytes.size(); ++i)
        if (bytes[i] != kUtf8Bom[i])
            return false;
    return true;
}
}  // namespace

void SseParser::appendNormalized(const QByteArray &bytes) {
    if (bytes.isEmpty() || m_overflowed)
        return;
    const qsizetype unread = m_buffer.size() - m_pos;
    if (unread + bytes.size() > kMaxBufferBytes) {
        m_overflowed = true;
        m_buffer.clear();
        m_pos = 0;
        m_scanPos = 0;
        m_skipNextLf = false;
        return;
    }
    if (m_pos > 0 && m_buffer.size() + bytes.size() > kMaxBufferBytes) {
        m_buffer.remove(0, m_pos);
        m_scanPos = qMax<qsizetype>(0, m_scanPos - m_pos);
        m_pos = 0;
    }
    // Never call reserve(size + bytes.size()) per chunk: preserve QByteArray's
    // geometric growth so 1-byte streaming stays amortized O(N).
    // Emit '\n' immediately on bare '\r' and swallow a single following '\n'
    // (if any) so CRLF, LF, and bare CR all work identically without stalling.
    for (char c : bytes) {
        if (m_skipNextLf) {
            m_skipNextLf = false;
            if (c == '\n')
                continue;
        }
        if (c == '\r') {
            m_buffer.append('\n');
            m_skipNextLf = true;
        } else {
            m_buffer.append(c);
        }
    }
}

QList<SseParser::Event> SseParser::feed(const QByteArray &chunk) {
    if (m_overflowed || chunk.isEmpty())
        return {};
    if (!m_bomChecked) {
        const qsizetype need = 3 - m_bomPending.size();
        const qsizetype take = qMin(need, chunk.size());
        m_bomPending.append(chunk.constData(), take);
        if (m_bomPending.size() < 3 && isBomPrefix(m_bomPending))
            return {};
        m_bomChecked = true;
        if (m_bomPending.size() == 3 && isBomPrefix(m_bomPending)) {
            m_bomPending.clear();
        } else {
            const QByteArray lead = std::move(m_bomPending);
            m_bomPending.clear();
            appendNormalized(lead);
        }
        if (take < chunk.size())
            appendNormalized(chunk.mid(take));
    } else {
        appendNormalized(chunk);
    }
    return takeEvents();
}

QList<SseParser::Event> SseParser::finish() {
    if (m_overflowed)
        return {};
    if (!m_bomChecked) {
        m_bomChecked = true;
        m_bomPending.clear();
    }
    // Per WHATWG HTML §9.2.6, any incomplete trailing event not terminated by a
    // blank line before EOF must be discarded.
    m_buffer.clear();
    m_pos = 0;
    m_scanPos = 0;
    m_skipNextLf = false;
    return {};
}

QList<SseParser::Event> SseParser::takeEvents() {
    QList<Event> events;
    while (m_pos < m_buffer.size()) {
        const qsizetype searchFrom = qMax(m_pos, m_scanPos);
        const qsizetype end = m_buffer.indexOf("\n\n", searchFrom);
        if (end < 0) {
            // Keep 1 byte of overlap so a '\n' at the end of this chunk pairs
            // with a leading '\n' in the next chunk without rescanning the prefix.
            m_scanPos = qMax(m_pos, m_buffer.size() - 1);
            break;
        }
        const QByteArrayView block(m_buffer.constData() + m_pos, end - m_pos);
        m_pos = end + 2;
        m_scanPos = m_pos;
        if (block.trimmed().isEmpty())
            continue;

        Event event;
        bool hasData = false;
        qsizetype lineStart = 0;
        while (lineStart <= block.size()) {
            const qsizetype nl = block.indexOf('\n', lineStart);
            const qsizetype lineEnd = nl < 0 ? block.size() : nl;
            const QByteArrayView line = block.sliced(lineStart, lineEnd - lineStart);
            lineStart = nl < 0 ? block.size() + 1 : nl + 1;
            if (line.isEmpty() || line.startsWith(':'))
                continue;
            const qsizetype colon = line.indexOf(':');
            const QByteArrayView field = colon < 0 ? line : line.sliced(0, colon);
            QByteArrayView value = colon < 0 ? QByteArrayView() : line.sliced(colon + 1);
            if (value.startsWith(' '))
                value = value.sliced(1);
            if (field == "event") {
                event.name = value.toByteArray();
            } else if (field == "data") {
                // Several data lines are one value, joined by newlines.
                if (hasData) {
                    event.data.append('\n');
                    event.data.append(value.constData(), value.size());
                } else {
                    event.data = value.toByteArray();
                    hasData = true;
                }
            }
        }
        // Per WHATWG HTML §9.2.6, events with no data field are suppressed.
        if (hasData)
            events.append(std::move(event));
    }
    if (m_pos >= m_buffer.size()) {
        m_buffer.clear();
        m_pos = 0;
        m_scanPos = 0;
    } else if (m_pos >= 65536 || (m_pos >= 4096 && m_pos * 2 >= m_buffer.size())) {
        m_buffer.remove(0, m_pos);
        m_scanPos = qMax<qsizetype>(0, m_scanPos - m_pos);
        m_pos = 0;
    }
    return events;
}
