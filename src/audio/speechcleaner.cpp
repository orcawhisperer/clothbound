#include "audio/speechcleaner.h"

#include "audio/speech.h"
#include "formats/htmltokenizer.h"

#include <QHash>
#include <QRegularExpression>
#include <QSet>
#include <QtGlobal>

namespace {

const QHash<QString, QString> &spokenLatexSymbols() {
    static const QHash<QString, QString> syms{
        // Greek lowercase
        {QStringLiteral("alpha"), QStringLiteral("alpha")},
        {QStringLiteral("beta"), QStringLiteral("beta")},
        {QStringLiteral("gamma"), QStringLiteral("gamma")},
        {QStringLiteral("delta"), QStringLiteral("delta")},
        {QStringLiteral("epsilon"), QStringLiteral("epsilon")},
        {QStringLiteral("varepsilon"), QStringLiteral("epsilon")},
        {QStringLiteral("zeta"), QStringLiteral("zeta")},
        {QStringLiteral("eta"), QStringLiteral("eta")},
        {QStringLiteral("theta"), QStringLiteral("theta")},
        {QStringLiteral("vartheta"), QStringLiteral("theta")},
        {QStringLiteral("iota"), QStringLiteral("iota")},
        {QStringLiteral("kappa"), QStringLiteral("kappa")},
        {QStringLiteral("varkappa"), QStringLiteral("kappa")},
        {QStringLiteral("lambda"), QStringLiteral("lambda")},
        {QStringLiteral("mu"), QStringLiteral("mu")},
        {QStringLiteral("nu"), QStringLiteral("nu")},
        {QStringLiteral("xi"), QStringLiteral("xi")},
        {QStringLiteral("omicron"), QStringLiteral("omicron")},
        {QStringLiteral("pi"), QStringLiteral("pi")},
        {QStringLiteral("varpi"), QStringLiteral("pi")},
        {QStringLiteral("rho"), QStringLiteral("rho")},
        {QStringLiteral("varrho"), QStringLiteral("rho")},
        {QStringLiteral("sigma"), QStringLiteral("sigma")},
        {QStringLiteral("varsigma"), QStringLiteral("sigma")},
        {QStringLiteral("tau"), QStringLiteral("tau")},
        {QStringLiteral("upsilon"), QStringLiteral("upsilon")},
        {QStringLiteral("phi"), QStringLiteral("phi")},
        {QStringLiteral("varphi"), QStringLiteral("phi")},
        {QStringLiteral("chi"), QStringLiteral("chi")},
        {QStringLiteral("psi"), QStringLiteral("psi")},
        {QStringLiteral("omega"), QStringLiteral("omega")},
        // Greek uppercase
        {QStringLiteral("Alpha"), QStringLiteral("Alpha")},
        {QStringLiteral("Beta"), QStringLiteral("Beta")},
        {QStringLiteral("Gamma"), QStringLiteral("Gamma")},
        {QStringLiteral("Delta"), QStringLiteral("Delta")},
        {QStringLiteral("Epsilon"), QStringLiteral("Epsilon")},
        {QStringLiteral("Zeta"), QStringLiteral("Zeta")},
        {QStringLiteral("Eta"), QStringLiteral("Eta")},
        {QStringLiteral("Theta"), QStringLiteral("Theta")},
        {QStringLiteral("Iota"), QStringLiteral("Iota")},
        {QStringLiteral("Kappa"), QStringLiteral("Kappa")},
        {QStringLiteral("Lambda"), QStringLiteral("Lambda")},
        {QStringLiteral("Mu"), QStringLiteral("Mu")},
        {QStringLiteral("Nu"), QStringLiteral("Nu")},
        {QStringLiteral("Xi"), QStringLiteral("Xi")},
        {QStringLiteral("Omicron"), QStringLiteral("Omicron")},
        {QStringLiteral("Pi"), QStringLiteral("Pi")},
        {QStringLiteral("Rho"), QStringLiteral("Rho")},
        {QStringLiteral("Sigma"), QStringLiteral("Sigma")},
        {QStringLiteral("Tau"), QStringLiteral("Tau")},
        {QStringLiteral("Upsilon"), QStringLiteral("Upsilon")},
        {QStringLiteral("Phi"), QStringLiteral("Phi")},
        {QStringLiteral("Chi"), QStringLiteral("Chi")},
        {QStringLiteral("Psi"), QStringLiteral("Psi")},
        {QStringLiteral("Omega"), QStringLiteral("Omega")},
        // Calculus & operators
        {QStringLiteral("nabla"), QStringLiteral("gradient")},
        {QStringLiteral("partial"), QStringLiteral("partial")},
        {QStringLiteral("sum"), QStringLiteral("sum")},
        {QStringLiteral("prod"), QStringLiteral("product")},
        {QStringLiteral("int"), QStringLiteral("integral")},
        {QStringLiteral("iint"), QStringLiteral("double integral")},
        {QStringLiteral("iiint"), QStringLiteral("triple integral")},
        {QStringLiteral("oint"), QStringLiteral("contour integral")},
        {QStringLiteral("infty"), QStringLiteral("infinity")},
        // Relations & logic
        {QStringLiteral("approx"), QStringLiteral("approximately")},
        {QStringLiteral("sim"), QStringLiteral("similar to")},
        {QStringLiteral("simeq"), QStringLiteral("approximately equal to")},
        {QStringLiteral("cong"), QStringLiteral("congruent to")},
        {QStringLiteral("equiv"), QStringLiteral("equivalent to")},
        {QStringLiteral("propto"), QStringLiteral("proportional to")},
        {QStringLiteral("le"), QStringLiteral("less than or equal to")},
        {QStringLiteral("leq"), QStringLiteral("less than or equal to")},
        {QStringLiteral("ge"), QStringLiteral("greater than or equal to")},
        {QStringLiteral("geq"), QStringLiteral("greater than or equal to")},
        {QStringLiteral("ne"), QStringLiteral("not equal to")},
        {QStringLiteral("neq"), QStringLiteral("not equal to")},
        {QStringLiteral("in"), QStringLiteral("in")},
        {QStringLiteral("notin"), QStringLiteral("not in")},
        {QStringLiteral("subset"), QStringLiteral("subset of")},
        {QStringLiteral("subseteq"), QStringLiteral("subset of")},
        {QStringLiteral("supset"), QStringLiteral("superset of")},
        {QStringLiteral("supseteq"), QStringLiteral("superset of")},
        {QStringLiteral("cup"), QStringLiteral("union")},
        {QStringLiteral("cap"), QStringLiteral("intersection")},
        {QStringLiteral("emptyset"), QStringLiteral("empty set")},
        {QStringLiteral("varnothing"), QStringLiteral("empty set")},
        {QStringLiteral("forall"), QStringLiteral("for all")},
        {QStringLiteral("exists"), QStringLiteral("there exists")},
        {QStringLiteral("nexists"), QStringLiteral("there does not exist")},
        {QStringLiteral("neg"), QStringLiteral("not")},
        {QStringLiteral("lnot"), QStringLiteral("not")},
        {QStringLiteral("land"), QStringLiteral("and")},
        {QStringLiteral("lor"), QStringLiteral("or")},
        // Arrows
        {QStringLiteral("to"), QStringLiteral("to")},
        {QStringLiteral("rightarrow"), QStringLiteral("to")},
        {QStringLiteral("longrightarrow"), QStringLiteral("to")},
        {QStringLiteral("leftarrow"), QStringLiteral("from")},
        {QStringLiteral("leftrightarrow"), QStringLiteral("if and only if")},
        {QStringLiteral("Rightarrow"), QStringLiteral("implies")},
        {QStringLiteral("implies"), QStringLiteral("implies")},
        {QStringLiteral("Leftrightarrow"), QStringLiteral("if and only if")},
        {QStringLiteral("iff"), QStringLiteral("if and only if")},
        {QStringLiteral("mapsto"), QStringLiteral("maps to")},
        // Binary & misc
        {QStringLiteral("times"), QStringLiteral("times")},
        {QStringLiteral("cdot"), QStringLiteral("dot")},
        {QStringLiteral("div"), QStringLiteral("divided by")},
        {QStringLiteral("pm"), QStringLiteral("plus or minus")},
        {QStringLiteral("mp"), QStringLiteral("minus or plus")},
        {QStringLiteral("oplus"), QStringLiteral("direct sum")},
        {QStringLiteral("otimes"), QStringLiteral("tensor product")},
        {QStringLiteral("perp"), QStringLiteral("perpendicular to")},
        {QStringLiteral("parallel"), QStringLiteral("parallel to")},
        {QStringLiteral("ell"), QStringLiteral("l")},
        {QStringLiteral("hbar"), QStringLiteral("h bar")},
        {QStringLiteral("degree"), QStringLiteral("degrees")},
        {QStringLiteral("cdots"), QStringLiteral(" ")},
        {QStringLiteral("ldots"), QStringLiteral(" ")},
        {QStringLiteral("dots"), QStringLiteral(" ")},
        {QStringLiteral("quad"), QStringLiteral(" ")},
        {QStringLiteral("qquad"), QStringLiteral(" ")},
    };
    return syms;
}

class LatexSpeechCleaner {
public:
    explicit LatexSpeechCleaner(const QString &src) : m_src(src) {}

    QString parseAll(int depth = 0) {
        if (depth > 24) {
            const qsizetype start = m_pos;
            int braces = 0;
            while (m_pos < m_src.size()) {
                if (m_src[m_pos] == QLatin1Char('{'))
                    ++braces;
                else if (m_src[m_pos] == QLatin1Char('}')) {
                    if (braces == 0)
                        break;
                    --braces;
                }
                ++m_pos;
            }
            return m_src.mid(start, m_pos - start);
        }
        QString out;
        while (m_pos < m_src.size()) {
            if (m_src[m_pos] == QLatin1Char('}')) {
                if (depth > 0)
                    break;
                // Consume stray unmatched '}' at top level rather than truncating the rest.
                ++m_pos;
                continue;
            }
            const qsizetype before = m_pos;
            appendPiece(out, parseAtom(depth));
            if (m_pos == before && m_pos < m_src.size())
                ++m_pos;
        }
        return out;
    }

    QString parseCommandAt(qsizetype &pos, int depth = 0) {
        m_pos = pos;
        const QString out = parseAtom(depth);
        pos = m_pos;
        return out;
    }

private:
    static void appendPiece(QString &out, const QString &piece) {
        if (piece.isEmpty())
            return;
        QStringView view(piece);
        if (!out.isEmpty() && out.back().isSpace()) {
            while (!view.isEmpty() && view.front().isSpace())
                view = view.sliced(1);
            if (view.isEmpty())
                return;
        }
        if (!out.isEmpty()) {
            const QChar prev = out.back();
            const QChar next = view.front();
            const bool needSpace = (prev.isLetterOrNumber() && next.isLetterOrNumber()) ||
                                   (prev == QLatin1Char(')') && next.isLetterOrNumber());
            if (needSpace)
                out += QLatin1Char(' ');
        }
        out += view;
    }

    void skipSpaces() {
        while (m_pos < m_src.size() && m_src[m_pos].isSpace())
            ++m_pos;
    }

    QString readRawGroup() {
        skipSpaces();
        if (m_pos >= m_src.size())
            return {};
        if (m_src[m_pos] != QLatin1Char('{'))
            return QString(m_src[m_pos++]);
        ++m_pos;
        int depth = 1;
        const qsizetype start = m_pos;
        while (m_pos < m_src.size() && depth > 0) {
            if (m_src[m_pos] == QLatin1Char('\\') && m_pos + 1 < m_src.size()) {
                m_pos += 2;
                continue;
            }
            if (m_src[m_pos] == QLatin1Char('{'))
                ++depth;
            else if (m_src[m_pos] == QLatin1Char('}'))
                --depth;
            if (depth > 0)
                ++m_pos;
        }
        const QString inner = m_src.mid(start, m_pos - start);
        if (m_pos < m_src.size() && m_src[m_pos] == QLatin1Char('}'))
            ++m_pos;
        return inner;
    }

    QString parseGroupOrAtom(int depth) {
        skipSpaces();
        if (m_pos >= m_src.size())
            return {};
        if (m_src[m_pos] == QLatin1Char('{')) {
            ++m_pos;
            const QString inner = parseAll(depth + 1);
            if (m_pos < m_src.size() && m_src[m_pos] == QLatin1Char('}'))
                ++m_pos;
            return inner.trimmed();
        }
        return parseBase(depth + 1).trimmed();
    }

    QString parseAtom(int depth) {
        QString base = parseBase(depth);
        QStringList subs;
        QStringList sups;
        while (m_pos < m_src.size()) {
            const qsizetype saved = m_pos;
            skipSpaces();
            if (m_pos < m_src.size() && (m_src[m_pos] == QLatin1Char('^') || m_src[m_pos] == QLatin1Char('_'))) {
                const bool isSup = m_src[m_pos++] == QLatin1Char('^');
                const QString script = parseGroupOrAtom(depth + 1);
                if (!script.isEmpty()) {
                    if (isSup)
                        sups.append(script);
                    else
                        subs.append(script);
                }
            } else {
                m_pos = saved;
                break;
            }
        }
        const bool isBigOp = base == QLatin1String("sum") || base == QLatin1String("product") ||
                             base.endsWith(QLatin1String("integral"));
        if (isBigOp && (!subs.isEmpty() || !sups.isEmpty())) {
            if (!subs.isEmpty())
                base += QStringLiteral(" from ") + subs.join(QLatin1Char(' '));
            if (!sups.isEmpty())
                base += QStringLiteral(" to ") + sups.join(QLatin1Char(' '));
            return base;
        }
        for (const QString &sub : std::as_const(subs))
            appendPiece(base, sub);
        for (qsizetype k = 0; k < sups.size(); ++k) {
            const QString &sup = sups[k];
            if (k == 0 && sup == QLatin1String("2"))
                appendPiece(base, QStringLiteral("squared"));
            else if (k == 0 && sup == QLatin1String("3"))
                appendPiece(base, QStringLiteral("cubed"));
            else
                appendPiece(base, QStringLiteral("to the power of ") + sup);
        }
        return base;
    }

    QString parseBase(int depth) {
        if (m_pos >= m_src.size())
            return {};
        if (depth > 24) {
            ++m_pos;
            return {};
        }
        const QChar c = m_src[m_pos];
        if (c == QLatin1Char('{')) {
            ++m_pos;
            const QString inner = parseAll(depth + 1);
            if (m_pos < m_src.size() && m_src[m_pos] == QLatin1Char('}'))
                ++m_pos;
            return inner;
        }
        if (c == QLatin1Char('\\'))
            return parseCommand(depth);
        if (c == QLatin1Char('^') || c == QLatin1Char('_')) {
            ++m_pos;
            return {};
        }
        if (c == QLatin1Char('<')) {
            ++m_pos;
            if (m_pos < m_src.size() && m_src[m_pos] == QLatin1Char('=')) {
                ++m_pos;
                return QStringLiteral(" is less than or equal to ");
            }
            return QStringLiteral(" is less than ");
        }
        if (c == QLatin1Char('>')) {
            ++m_pos;
            if (m_pos < m_src.size() && m_src[m_pos] == QLatin1Char('=')) {
                ++m_pos;
                return QStringLiteral(" is greater than or equal to ");
            }
            return QStringLiteral(" is greater than ");
        }
        if (c == QLatin1Char('&') || c == QLatin1Char('~')) {
            ++m_pos;
            return QStringLiteral(" ");
        }
        if (c.isSpace()) {
            while (m_pos < m_src.size() && m_src[m_pos].isSpace())
                ++m_pos;
            return QStringLiteral(" ");
        }
        ++m_pos;
        return QString(c);
    }

    QString parseCommand(int depth) {
        ++m_pos;
        if (m_pos >= m_src.size())
            return {};
        const QChar next = m_src[m_pos];
        if (!next.isLetter()) {
            ++m_pos;
            switch (next.unicode()) {
            case '\\':
            case ',':
            case ';':
            case ':':
            case ' ':
            case '!':
                return QStringLiteral(" ");
            case '%':
            case '$':
            case '#':
                return QString(next);
            case '&':
                return QStringLiteral(" and ");
            default:
                return QStringLiteral(" ");
            }
        }
        const qsizetype start = m_pos;
        while (m_pos < m_src.size() && m_src[m_pos].isLetter())
            ++m_pos;
        const QString cmd = m_src.mid(start, m_pos - start);

        if (cmd == QLatin1String("frac") || cmd == QLatin1String("dfrac") || cmd == QLatin1String("tfrac")) {
            const QString num = parseGroupOrAtom(depth + 1).trimmed();
            const QString den = parseGroupOrAtom(depth + 1).trimmed();
            if (!num.isEmpty() && !den.isEmpty())
                return num + QStringLiteral(" over ") + den;
            return num + den;
        }
        if (cmd == QLatin1String("binom") || cmd == QLatin1String("dbinom") || cmd == QLatin1String("tbinom")) {
            const QString n = parseGroupOrAtom(depth + 1).trimmed();
            const QString k = parseGroupOrAtom(depth + 1).trimmed();
            return n + QStringLiteral(" choose ") + k;
        }
        if (cmd == QLatin1String("sqrt")) {
            QString index;
            skipSpaces();
            if (m_pos < m_src.size() && m_src[m_pos] == QLatin1Char('[')) {
                ++m_pos;
                const qsizetype idxStart = m_pos;
                while (m_pos < m_src.size() && m_src[m_pos] != QLatin1Char(']'))
                    ++m_pos;
                index = LatexSpeechCleaner(m_src.mid(idxStart, m_pos - idxStart)).parseAll(depth + 1).trimmed();
                if (m_pos < m_src.size() && m_src[m_pos] == QLatin1Char(']'))
                    ++m_pos;
            }
            const QString body = parseGroupOrAtom(depth + 1).trimmed();
            if (index == QLatin1String("3"))
                return QStringLiteral("cube root of ") + body;
            if (!index.isEmpty())
                return index + QStringLiteral("th root of ") + body;
            return QStringLiteral("square root of ") + body;
        }
        if (cmd == QLatin1String("text") || cmd == QLatin1String("mathrm") || cmd == QLatin1String("textrm") ||
            cmd == QLatin1String("operatorname") || cmd == QLatin1String("mathsf") || cmd == QLatin1String("mathtt") ||
            cmd == QLatin1String("mathbf") || cmd == QLatin1String("textbf") || cmd == QLatin1String("bm") ||
            cmd == QLatin1String("boldsymbol") || cmd == QLatin1String("mathit") || cmd == QLatin1String("mathbb") ||
            cmd == QLatin1String("mathcal") || cmd == QLatin1String("mathscr")) {
            return LatexSpeechCleaner(readRawGroup()).parseAll(depth + 1).trimmed();
        }
        if (cmd == QLatin1String("hat") || cmd == QLatin1String("widehat"))
            return parseGroupOrAtom(depth + 1) + QStringLiteral(" hat");
        if (cmd == QLatin1String("bar") || cmd == QLatin1String("overline"))
            return parseGroupOrAtom(depth + 1) + QStringLiteral(" bar");
        if (cmd == QLatin1String("tilde") || cmd == QLatin1String("widetilde"))
            return parseGroupOrAtom(depth + 1) + QStringLiteral(" tilde");
        if (cmd == QLatin1String("vec"))
            return QStringLiteral("vector ") + parseGroupOrAtom(depth + 1);
        if (cmd == QLatin1String("dot") || cmd == QLatin1String("ddot"))
            return parseGroupOrAtom(depth + 1);
        if (cmd == QLatin1String("begin") || cmd == QLatin1String("end")) {
            (void)readRawGroup();
            return QStringLiteral(" ");
        }
        if (cmd == QLatin1String("left") || cmd == QLatin1String("right") || cmd == QLatin1String("big") ||
            cmd == QLatin1String("Big") || cmd == QLatin1String("bigg") || cmd == QLatin1String("Bigg") ||
            cmd == QLatin1String("limits") || cmd == QLatin1String("nolimits") ||
            cmd == QLatin1String("displaystyle") || cmd == QLatin1String("textstyle")) {
            skipSpaces();
            if ((cmd == QLatin1String("left") || cmd == QLatin1String("right")) && m_pos < m_src.size() &&
                m_src[m_pos] == QLatin1Char('.'))
                ++m_pos;
            return {};
        }
        if (const auto it = spokenLatexSymbols().constFind(cmd); it != spokenLatexSymbols().constEnd())
            return *it;
        return cmd;
    }

    QString m_src;
    qsizetype m_pos = 0;
};

bool looksLikeCurrencySpan(const QString &inner) {
    if (inner.isEmpty())
        return true;
    if (inner[0].isDigit() && inner.contains(QLatin1Char(' '))) {
        static const QRegularExpression mathOps(QStringLiteral("[\\\\^_=<>+*/{}\\[\\]()]"));
        if (!mathOps.match(inner).hasMatch())
            return true;
    }
    return false;
}

bool isKnownBareLatexCommand(const QString &cmd) {
    static const QSet<QString> structural{
        QStringLiteral("frac"),    QStringLiteral("dfrac"),   QStringLiteral("tfrac"),   QStringLiteral("sqrt"),
        QStringLiteral("binom"),   QStringLiteral("dbinom"),  QStringLiteral("tbinom"),  QStringLiteral("text"),
        QStringLiteral("mathrm"),  QStringLiteral("textrm"),  QStringLiteral("mathbf"),  QStringLiteral("textbf"),
        QStringLiteral("mathbb"),  QStringLiteral("mathcal"), QStringLiteral("mathscr"), QStringLiteral("operatorname"),
        QStringLiteral("hat"),     QStringLiteral("widehat"), QStringLiteral("bar"),     QStringLiteral("overline"),
        QStringLiteral("tilde"),   QStringLiteral("vec"),     QStringLiteral("left"),    QStringLiteral("right"),
        QStringLiteral("begin"),   QStringLiteral("end"),
    };
    return structural.contains(cmd) || spokenLatexSymbols().contains(cmd);
}

bool isEscapedAt(const QString &text, qsizetype idx) {
    qsizetype slashes = 0;
    while (idx - 1 - slashes >= 0 && text[idx - 1 - slashes] == QLatin1Char('\\'))
        ++slashes;
    return (slashes & 1) != 0;
}

// Finds a CommonMark closing backtick run of exact length `tickLen` starting at `from`.
// Returns the index of the closing run, or -1 if unmatched.
qsizetype findClosingBackticks(const QString &text, qsizetype from, qsizetype tickLen) {
    const qsizetype n = text.size();
    qsizetype j = from;
    while (j < n) {
        if (text[j] == QLatin1Char('`')) {
            qsizetype run = 0;
            while (j + run < n && text[j + run] == QLatin1Char('`'))
                ++run;
            if (run == tickLen)
                return j;
            j += run;
        } else {
            ++j;
        }
    }
    return -1;
}

// Matches a CommonMark opening code fence at `lineStart`: 0..3 spaces followed by >=3 '`' or '~'.
bool matchFenceStart(const QString &text, qsizetype lineStart, qsizetype lineEnd, QChar &fenceChar,
                     qsizetype &fenceLen) {
    qsizetype p = lineStart;
    int spaces = 0;
    while (p < lineEnd && text[p] == QLatin1Char(' ') && spaces < 3) {
        ++p;
        ++spaces;
    }
    if (p >= lineEnd || (text[p] != QLatin1Char('`') && text[p] != QLatin1Char('~')))
        return false;
    const QChar ch = text[p];
    qsizetype run = 0;
    while (p + run < lineEnd && text[p + run] == ch)
        ++run;
    if (run < 3)
        return false;
    // Backtick fence info string cannot contain backticks (CommonMark §4.5).
    if (ch == QLatin1Char('`')) {
        for (qsizetype k = p + run; k < lineEnd; ++k)
            if (text[k] == QLatin1Char('`'))
                return false;
    }
    fenceChar = ch;
    fenceLen = run;
    return true;
}

bool matchFenceClose(const QString &text, qsizetype lineStart, qsizetype lineEnd, QChar fenceChar, qsizetype minLen) {
    qsizetype p = lineStart;
    int spaces = 0;
    while (p < lineEnd && text[p] == QLatin1Char(' ') && spaces < 3) {
        ++p;
        ++spaces;
    }
    qsizetype run = 0;
    while (p + run < lineEnd && text[p + run] == fenceChar)
        ++run;
    if (run < minLen)
        return false;
    for (qsizetype k = p + run; k < lineEnd; ++k)
        if (text[k] != QLatin1Char(' ') && text[k] != QLatin1Char('\t'))
            return false;
    return true;
}

constexpr QChar kSentinelOpen = QChar(0xE000);
constexpr QChar kSentinelClose = QChar(0xE001);

QString extractCodeSpansAndFences(const QString &text, QStringList &saved) {
    QString out;
    out.reserve(text.size());
    const qsizetype n = text.size();
    qsizetype i = 0;
    QSet<qsizetype> failedTickLens;

    while (i < n) {
        // 1. Fenced code blocks at start of line.
        if (i == 0 || text[i - 1] == QLatin1Char('\n')) {
            qsizetype lineEnd = text.indexOf(QLatin1Char('\n'), i);
            if (lineEnd < 0)
                lineEnd = n;
            QChar fenceChar;
            qsizetype fenceLen = 0;
            if (matchFenceStart(text, i, lineEnd, fenceChar, fenceLen)) {
                qsizetype bodyStart = (lineEnd < n) ? lineEnd + 1 : n;
                qsizetype pos = bodyStart;
                qsizetype bodyEnd = n;
                qsizetype nextAfter = n;
                while (pos < n) {
                    qsizetype curEnd = text.indexOf(QLatin1Char('\n'), pos);
                    if (curEnd < 0)
                        curEnd = n;
                    if (matchFenceClose(text, pos, curEnd, fenceChar, fenceLen)) {
                        bodyEnd = pos;
                        nextAfter = (curEnd < n) ? curEnd + 1 : n;
                        break;
                    }
                    pos = (curEnd < n) ? curEnd + 1 : n;
                }
                QString body = text.mid(bodyStart, qMax<qsizetype>(0, bodyEnd - bodyStart)).trimmed();
                if (!body.isEmpty()) {
                    const qsizetype idx = saved.size();
                    saved.append(body);
                    if (!out.isEmpty() && out.back() != QLatin1Char('\n'))
                        out += QLatin1Char('\n');
                    out += kSentinelOpen;
                    out += QString::number(idx);
                    out += kSentinelClose;
                    out += QLatin1Char('\n');
                }
                i = nextAfter;
                continue;
            }
        }

        // 2. Inline code spans (CommonMark multi-backtick runs).
        if (text[i] == QLatin1Char('`') && !isEscapedAt(text, i)) {
            qsizetype run = 0;
            while (i + run < n && text[i + run] == QLatin1Char('`'))
                ++run;
            qsizetype close = failedTickLens.contains(run) ? -1 : findClosingBackticks(text, i + run, run);
            if (close < 0) {
                failedTickLens.insert(run);
                out.append(text.mid(i, run));
                i += run;
                continue;
            }
            QString inner = text.mid(i + run, close - (i + run));
            if (inner.size() >= 2 && inner.front() == QLatin1Char(' ') && inner.back() == QLatin1Char(' ') &&
                !inner.trimmed().isEmpty()) {
                inner = inner.mid(1, inner.size() - 2);
            }
            const qsizetype idx = saved.size();
            saved.append(inner);
            out += kSentinelOpen;
            out += QString::number(idx);
            out += kSentinelClose;
            i = close + run;
            continue;
        }

        out += text[i++];
    }
    return out;
}

QString restoreSavedCode(const QString &text, const QStringList &saved) {
    if (saved.isEmpty() || !text.contains(kSentinelOpen))
        return text;
    QString out;
    out.reserve(text.size() + 64);
    const qsizetype n = text.size();
    qsizetype i = 0;
    while (i < n) {
        if (text[i] == kSentinelOpen) {
            const qsizetype end = text.indexOf(kSentinelClose, i + 1);
            if (end > i + 1) {
                bool ok = false;
                const qsizetype idx = text.mid(i + 1, end - (i + 1)).toLongLong(&ok);
                if (ok && idx >= 0 && idx < saved.size()) {
                    out += saved[idx];
                    i = end + 1;
                    continue;
                }
            }
        }
        out += text[i++];
    }
    return out;
}

const QSet<QString> &knownHtmlTags() {
    static const QSet<QString> tags{
        QStringLiteral("a"),          QStringLiteral("abbr"),       QStringLiteral("address"),
        QStringLiteral("article"),    QStringLiteral("aside"),      QStringLiteral("audio"),
        QStringLiteral("b"),          QStringLiteral("bdi"),        QStringLiteral("bdo"),
        QStringLiteral("blockquote"), QStringLiteral("body"),       QStringLiteral("br"),
        QStringLiteral("button"),     QStringLiteral("caption"),    QStringLiteral("cite"),
        QStringLiteral("code"),       QStringLiteral("col"),        QStringLiteral("colgroup"),
        QStringLiteral("data"),       QStringLiteral("dd"),         QStringLiteral("del"),
        QStringLiteral("details"),    QStringLiteral("dfn"),        QStringLiteral("div"),
        QStringLiteral("dl"),         QStringLiteral("dt"),         QStringLiteral("em"),
        QStringLiteral("figcaption"), QStringLiteral("figure"),     QStringLiteral("footer"),
        QStringLiteral("form"),       QStringLiteral("h1"),         QStringLiteral("h2"),
        QStringLiteral("h3"),         QStringLiteral("h4"),         QStringLiteral("h5"),
        QStringLiteral("h6"),         QStringLiteral("head"),       QStringLiteral("header"),
        QStringLiteral("hr"),         QStringLiteral("html"),       QStringLiteral("i"),
        QStringLiteral("iframe"),     QStringLiteral("img"),        QStringLiteral("input"),
        QStringLiteral("ins"),        QStringLiteral("kbd"),        QStringLiteral("label"),
        QStringLiteral("legend"),     QStringLiteral("li"),         QStringLiteral("link"),
        QStringLiteral("main"),       QStringLiteral("mark"),       QStringLiteral("math"),
        QStringLiteral("meta"),       QStringLiteral("meter"),      QStringLiteral("nav"),
        QStringLiteral("noscript"),   QStringLiteral("ol"),         QStringLiteral("optgroup"),
        QStringLiteral("option"),     QStringLiteral("output"),     QStringLiteral("p"),
        QStringLiteral("picture"),    QStringLiteral("pre"),        QStringLiteral("progress"),
        QStringLiteral("q"),          QStringLiteral("rp"),         QStringLiteral("rt"),
        QStringLiteral("ruby"),       QStringLiteral("s"),          QStringLiteral("samp"),
        QStringLiteral("script"),     QStringLiteral("section"),    QStringLiteral("select"),
        QStringLiteral("small"),      QStringLiteral("source"),     QStringLiteral("span"),
        QStringLiteral("strong"),     QStringLiteral("style"),      QStringLiteral("sub"),
        QStringLiteral("summary"),    QStringLiteral("sup"),        QStringLiteral("svg"),
        QStringLiteral("table"),      QStringLiteral("tbody"),      QStringLiteral("td"),
        QStringLiteral("template"),   QStringLiteral("textarea"),   QStringLiteral("tfoot"),
        QStringLiteral("th"),         QStringLiteral("thead"),      QStringLiteral("time"),
        QStringLiteral("title"),      QStringLiteral("tr"),         QStringLiteral("track"),
        QStringLiteral("u"),          QStringLiteral("ul"),         QStringLiteral("var"),
        QStringLiteral("video"),      QStringLiteral("wbr"),
    };
    return tags;
}

bool isHtmlBreakTag(const QString &tagLower, bool closing) {
    if (tagLower == QLatin1String("br") || tagLower == QLatin1String("hr"))
        return true;
    if (!closing)
        return false;
    return tagLower == QLatin1String("p") || tagLower == QLatin1String("div") || tagLower == QLatin1String("li") ||
           tagLower == QLatin1String("tr") || tagLower == QLatin1String("blockquote") ||
           tagLower == QLatin1String("pre") || tagLower == QLatin1String("section") ||
           tagLower == QLatin1String("article") ||
           (tagLower.size() == 2 && tagLower[0] == QLatin1Char('h') && tagLower[1] >= QLatin1Char('1') &&
            tagLower[1] <= QLatin1Char('6'));
}

bool looksLikeHtmlAttrTail(QStringView tail) {
    const QStringView t = tail.trimmed();
    if (t.isEmpty() || t == u"/")
        return true;
    if (t.contains(QLatin1Char('=')))
        return true;
    // Allow a single bare boolean attribute (e.g. <details open>, <input disabled/>).
    QStringView check = t;
    if (check.endsWith(QLatin1Char('/')))
        check = check.chopped(1).trimmed();
    if (check.isEmpty())
        return true;
    for (QChar ch : check)
        if (!ch.isLetter() && ch != QLatin1Char('-'))
            return false;
    static const QSet<QString> boolAttrs{
        QStringLiteral("open"), QStringLiteral("disabled"), QStringLiteral("checked"),
        QStringLiteral("hidden"), QStringLiteral("controls"), QStringLiteral("readonly"),
        QStringLiteral("required"), QStringLiteral("selected"), QStringLiteral("multiple"),
        QStringLiteral("autoplay"), QStringLiteral("loop"), QStringLiteral("muted"),
    };
    return boolAttrs.contains(check.toString().toLower());
}

// Linear O(N) HTML tag stripper that removes real HTML tags & comments while
// preserving C++ generics (std::vector<int>) and prose inequalities (x < b and c > y).
QString stripKnownHtmlTags(const QString &text) {
    if (!text.contains(QLatin1Char('<')))
        return text;
    QString out;
    out.reserve(text.size());
    const qsizetype n = text.size();
    qsizetype i = 0;
    bool noCommentClose = false;

    while (i < n) {
        if (text[i] != QLatin1Char('<')) {
            out += text[i++];
            continue;
        }
        // HTML comment <!-- ... -->
        if (!noCommentClose && i + 3 < n && text[i + 1] == QLatin1Char('!') && text[i + 2] == QLatin1Char('-') &&
            text[i + 3] == QLatin1Char('-')) {
            const qsizetype end = text.indexOf(QStringLiteral("-->"), i + 4);
            if (end >= 0) {
                i = end + 3;
                continue;
            }
            noCommentClose = true;
            out += text[i++];
            continue;
        }
        qsizetype p = i + 1;
        bool closing = false;
        if (p < n && text[p] == QLatin1Char('/')) {
            closing = true;
            ++p;
        }
        while (p < n && text[p].isSpace())
            ++p;
        const qsizetype nameStart = p;
        while (p < n && (text[p].isLetterOrNumber() || text[p] == QLatin1Char('-')))
            ++p;
        const qsizetype nameLen = p - nameStart;
        if (nameLen == 0 || nameLen > 16 || !text[nameStart].isLetter()) {
            out += text[i++];
            continue;
        }
        const QString tagLower = text.mid(nameStart, nameLen).toLower();
        if (!knownHtmlTags().contains(tagLower)) {
            out += text[i++];
            continue;
        }
        if (p < n && !text[p].isSpace() && text[p] != QLatin1Char('>') && text[p] != QLatin1Char('/')) {
            out += text[i++];
            continue;
        }
        // Find closing '>' respecting quoted attribute values, bounded against unclosed '<'.
        qsizetype q = p;
        QChar quote;
        qsizetype closeGt = -1;
        const qsizetype maxScan = qMin<qsizetype>(n, p + 1024);
        while (q < maxScan) {
            const QChar ch = text[q];
            if (!quote.isNull()) {
                if (ch == quote)
                    quote = QChar();
            } else {
                if (ch == QLatin1Char('"') || ch == QLatin1Char('\''))
                    quote = ch;
                else if (ch == QLatin1Char('<'))
                    break;
                else if (ch == QLatin1Char('>')) {
                    closeGt = q;
                    break;
                }
            }
            ++q;
        }
        if (closeGt < 0) {
            out += text[i++];
            continue;
        }
        const QStringView tail = QStringView(text).sliced(p, closeGt - p);
        if (closing ? !tail.trimmed().isEmpty() : !looksLikeHtmlAttrTail(tail)) {
            out += text[i++];
            continue;
        }
        if (isHtmlBreakTag(tagLower, closing))
            out += QLatin1Char('\n');
        i = closeGt + 1;
    }
    return out;
}

// Linear O(N) Markdown image/link/ref-link stripper: ![alt](url) -> alt, [label](url) -> label, [label][ref] -> label.
QString stripMarkdownLinks(const QString &text) {
    if (!text.contains(QLatin1Char('[')))
        return text;
    QString out;
    out.reserve(text.size());
    const qsizetype n = text.size();
    qsizetype i = 0;
    qsizetype noCloseParenUntil = -1;
    qsizetype nextCloseParen = -1;
    while (i < n) {
        const bool isImage = (text[i] == QLatin1Char('!') && i + 1 < n && text[i + 1] == QLatin1Char('['));
        const qsizetype bracketStart = isImage ? i + 1 : i;
        if (text[bracketStart] != QLatin1Char('[') || isEscapedAt(text, bracketStart)) {
            out += text[i++];
            continue;
        }
        // Scan for matching ']' on the same line (bounded, no nesting of '[').
        qsizetype closeBracket = -1;
        for (qsizetype j = bracketStart + 1; j < n; ++j) {
            const QChar ch = text[j];
            if (ch == QLatin1Char('\n') || ch == QLatin1Char('['))
                break;
            if (ch == QLatin1Char(']') && !isEscapedAt(text, j)) {
                closeBracket = j;
                break;
            }
        }
        if (closeBracket < 0 || (!isImage && closeBracket == bracketStart + 1) || closeBracket + 1 >= n) {
            out += text[i++];
            continue;
        }
        const QChar after = text[closeBracket + 1];
        if (after == QLatin1Char('(')) {
            // Balanced single-line (...) URL scan with monotonic next-')' cursor and 2048-char cap
            // so unmatched '[a](' runs stay strictly O(N) with or without a trailing ')'.
            const qsizetype parenStart = closeBracket + 2;
            if (parenStart >= noCloseParenUntil) {
                if (nextCloseParen < parenStart) {
                    qsizetype scan = parenStart;
                    nextCloseParen = -1;
                    while (scan < n && text[scan] != QLatin1Char('\n')) {
                        if (text[scan] == QLatin1Char(')') && !isEscapedAt(text, scan)) {
                            nextCloseParen = scan;
                            break;
                        }
                        ++scan;
                    }
                    if (nextCloseParen < 0)
                        noCloseParenUntil = scan;
                }
                const qsizetype parenLimit = qMin(n, parenStart + 2048);
                if (nextCloseParen >= parenStart && nextCloseParen < parenLimit) {
                    int parenDepth = 1;
                    qsizetype closeParen = -1;
                    for (qsizetype j = parenStart; j < parenLimit; ++j) {
                        const QChar ch = text[j];
                        if (ch == QLatin1Char('\n'))
                            break;
                        if (ch == QLatin1Char('(') && !isEscapedAt(text, j)) {
                            ++parenDepth;
                        } else if (ch == QLatin1Char(')') && !isEscapedAt(text, j)) {
                            --parenDepth;
                            if (parenDepth == 0) {
                                closeParen = j;
                                break;
                            }
                        }
                    }
                    if (closeParen >= 0) {
                        out += QStringView(text).sliced(bracketStart + 1, closeBracket - (bracketStart + 1));
                        i = closeParen + 1;
                        continue;
                    }
                }
            }
        } else if (!isImage && after == QLatin1Char('[')) {
            qsizetype closeRef = -1;
            for (qsizetype j = closeBracket + 2; j < n; ++j) {
                const QChar ch = text[j];
                if (ch == QLatin1Char('\n') || ch == QLatin1Char('['))
                    break;
                if (ch == QLatin1Char(']') && !isEscapedAt(text, j)) {
                    closeRef = j;
                    break;
                }
            }
            if (closeRef >= 0) {
                out += QStringView(text).sliced(bracketStart + 1, closeBracket - (bracketStart + 1));
                i = closeRef + 1;
                continue;
            }
        }
        out += text[i++];
    }
    return out;
}

bool isHorizontalRuleLine(QStringView line) {
    QChar mark;
    int count = 0;
    for (QChar c : line) {
        if (c == QLatin1Char(' ') || c == QLatin1Char('\t'))
            continue;
        if (c == QLatin1Char('-') || c == QLatin1Char('*') || c == QLatin1Char('_')) {
            if (mark.isNull())
                mark = c;
            else if (c != mark)
                return false;
            ++count;
        } else {
            return false;
        }
    }
    return count >= 3;
}

bool isTableSeparatorLine(QStringView line) {
    QStringView trimmed = line.trimmed();
    if (trimmed.isEmpty() || !trimmed.contains(QLatin1Char('-')))
        return false;
    if (trimmed.startsWith(QLatin1Char('|')))
        trimmed = trimmed.sliced(1);
    if (trimmed.endsWith(QLatin1Char('|')))
        trimmed = trimmed.chopped(1);
    if (!line.contains(QLatin1Char('|')))
        return false;
    int cells = 0;
    qsizetype pos = 0;
    while (pos <= trimmed.size()) {
        qsizetype bar = trimmed.indexOf(QLatin1Char('|'), pos);
        if (bar < 0)
            bar = trimmed.size();
        QStringView cell = trimmed.sliced(pos, bar - pos).trimmed();
        if (cell.startsWith(QLatin1Char(':')))
            cell = cell.sliced(1);
        if (cell.endsWith(QLatin1Char(':')))
            cell = cell.chopped(1);
        if (cell.size() < 3)
            return false;
        for (QChar c : cell)
            if (c != QLatin1Char('-'))
                return false;
        ++cells;
        if (bar == trimmed.size())
            break;
        pos = bar + 1;
    }
    return cells >= 1;
}

// Linear O(L) paired delimiter stripper (replaces backtracking emphasis regexes).
QString stripPairedDelimiter(const QString &line, QChar ch, int runLen, bool wordBoundaryGuard) {
    if (line.size() < runLen * 2 + 1 || !line.contains(ch))
        return line;
    QString out;
    out.reserve(line.size());
    const qsizetype n = line.size();
    qsizetype i = 0;
    auto isWordChar = [](QChar c) { return c.isLetterOrNumber() || c == QLatin1Char('_'); };

    while (i < n) {
        bool matchOpen = (i + runLen <= n);
        if (matchOpen) {
            for (int k = 0; k < runLen; ++k)
                if (line[i + k] != ch) {
                    matchOpen = false;
                    break;
                }
        }
        // Require exact run length (don't match ** as *).
        if (matchOpen && ((i > 0 && line[i - 1] == ch) || (i + runLen < n && line[i + runLen] == ch)))
            matchOpen = false;
        if (matchOpen && isEscapedAt(line, i))
            matchOpen = false;
        if (matchOpen && (i + runLen >= n || line[i + runLen].isSpace()))
            matchOpen = false;
        if (matchOpen && wordBoundaryGuard && i > 0 && isWordChar(line[i - 1]))
            matchOpen = false;

        if (!matchOpen) {
            out += line[i++];
            continue;
        }

        // Scan forward for a matching closing run of exact length `runLen`.
        qsizetype close = -1;
        for (qsizetype j = i + runLen + 1; j + runLen <= n; ++j) {
            if (line[j] != ch)
                continue;
            bool exact = true;
            for (int k = 1; k < runLen; ++k)
                if (line[j + k] != ch) {
                    exact = false;
                    break;
                }
            if (!exact)
                continue;
            if ((j > 0 && line[j - 1] == ch) || (j + runLen < n && line[j + runLen] == ch))
                continue;
            if (isEscapedAt(line, j))
                continue;
            if (line[j - 1].isSpace())
                continue;
            if (wordBoundaryGuard && j + runLen < n && isWordChar(line[j + runLen]))
                continue;
            close = j;
            break;
        }
        if (close < 0) {
            // No matching closer exists anywhere later on this line; copy remaining verbatim (O(L)).
            out += QStringView(line).sliced(i);
            return out;
        }
        out += QStringView(line).sliced(i + runLen, close - (i + runLen));
        i = close + runLen;
    }
    return out;
}

}  // namespace

namespace SpeechCleaner {

QString cleanLatexForSpeech(const QString &text) {
    QString out;
    out.reserve(text.size());
    const qsizetype n = text.size();
    qsizetype i = 0;
    bool noCloseDoubleDollar = false;
    bool noCloseBracket = false;
    bool noCloseParen = false;
    qsizetype noSingleDollarUntil = -1;
    QSet<qsizetype> failedTickLens;

    auto appendSpaced = [&out](const QString &spoken) {
        const QString trimmed = spoken.trimmed();
        if (trimmed.isEmpty())
            return;
        if (!out.isEmpty() && !out.back().isSpace() && out.back() != QLatin1Char('(') && out.back() != QLatin1Char('['))
            out += QLatin1Char(' ');
        out += trimmed;
    };

    while (i < n) {
        // Preserve fenced code blocks untouched when cleanLatexForSpeech is called directly.
        if (i == 0 || text[i - 1] == QLatin1Char('\n')) {
            qsizetype lineEnd = text.indexOf(QLatin1Char('\n'), i);
            if (lineEnd < 0)
                lineEnd = n;
            QChar fenceChar;
            qsizetype fenceLen = 0;
            if (matchFenceStart(text, i, lineEnd, fenceChar, fenceLen)) {
                qsizetype pos = (lineEnd < n) ? lineEnd + 1 : n;
                qsizetype nextAfter = n;
                while (pos < n) {
                    qsizetype curEnd = text.indexOf(QLatin1Char('\n'), pos);
                    if (curEnd < 0)
                        curEnd = n;
                    if (matchFenceClose(text, pos, curEnd, fenceChar, fenceLen)) {
                        nextAfter = (curEnd < n) ? curEnd + 1 : n;
                        break;
                    }
                    pos = (curEnd < n) ? curEnd + 1 : n;
                }
                out += QStringView(text).sliced(i, nextAfter - i);
                i = nextAfter;
                continue;
            }
        }

        // Preserve CommonMark inline code spans; unmatched backticks emit literally instead of
        // locking the rest of the document into code mode.
        if (text[i] == QLatin1Char('`') && !isEscapedAt(text, i)) {
            qsizetype run = 0;
            while (i + run < n && text[i + run] == QLatin1Char('`'))
                ++run;
            qsizetype close = failedTickLens.contains(run) ? -1 : findClosingBackticks(text, i + run, run);
            if (close < 0) {
                failedTickLens.insert(run);
                out += QStringView(text).sliced(i, run);
                i += run;
                continue;
            }
            out += QStringView(text).sliced(i, close + run - i);
            i = close + run;
            continue;
        }
        const bool escaped = isEscapedAt(text, i);

        // Display math: $$...$$
        if (!escaped && i + 1 < n && text[i] == QLatin1Char('$') && text[i + 1] == QLatin1Char('$')) {
            const qsizetype close = noCloseDoubleDollar ? -1 : text.indexOf(QStringLiteral("$$"), i + 2);
            if (close > i + 2) {
                appendSpaced(LatexSpeechCleaner(text.mid(i + 2, close - (i + 2))).parseAll());
                i = close + 2;
                continue;
            }
            if (close < 0)
                noCloseDoubleDollar = true;
            // Stray unmatched $$
            i += 2;
            continue;
        }
        // Display math: \[...\]
        if (!escaped && !noCloseBracket && i + 1 < n && text[i] == QLatin1Char('\\') && text[i + 1] == QLatin1Char('[')) {
            const qsizetype close = text.indexOf(QStringLiteral("\\]"), i + 2);
            if (close > i + 2) {
                appendSpaced(LatexSpeechCleaner(text.mid(i + 2, close - (i + 2))).parseAll());
                i = close + 2;
                continue;
            }
            if (close < 0)
                noCloseBracket = true;
        }
        // Inline math: \(...\)
        if (!escaped && !noCloseParen && i + 1 < n && text[i] == QLatin1Char('\\') && text[i + 1] == QLatin1Char('(')) {
            const qsizetype close = text.indexOf(QStringLiteral("\\)"), i + 2);
            if (close > i + 2) {
                appendSpaced(LatexSpeechCleaner(text.mid(i + 2, close - (i + 2))).parseAll());
                i = close + 2;
                continue;
            }
            if (close < 0)
                noCloseParen = true;
        }
        // Inline math: $...$ (preserving currency spans like "$5 to $10")
        if (!escaped && i >= noSingleDollarUntil && text[i] == QLatin1Char('$') && i + 1 < n &&
            text[i + 1] != QLatin1Char('$') && !text[i + 1].isSpace()) {
            qsizetype j = i + 1;
            qsizetype close = -1;
            while (j < n) {
                if (text[j] == QLatin1Char('\n') && j + 1 < n && text[j + 1] == QLatin1Char('\n'))
                    break;
                if (text[j] == QLatin1Char('`'))
                    break;
                if (text[j] == QLatin1Char('$') && !isEscapedAt(text, j)) {
                    if (!text[j - 1].isSpace() &&
                        (j + 1 >= n || (!text[j + 1].isDigit() && text[j + 1] != QLatin1Char('$')))) {
                        close = j;
                        break;
                    }
                }
                ++j;
            }
            if (close > i + 1) {
                const QString inner = text.mid(i + 1, close - (i + 1));
                if (!looksLikeCurrencySpan(inner)) {
                    appendSpaced(LatexSpeechCleaner(inner).parseAll());
                    i = close + 1;
                    continue;
                }
            } else if (close < 0) {
                noSingleDollarUntil = j;
            }
        }
        // Bare LaTeX command outside math delimiters (e.g. "\frac{a}{b}", "\alpha", "\nabla", "\sqrt{x}").
        if (text[i] == QLatin1Char('\\') && !escaped && i + 1 < n && text[i + 1].isLetter()) {
            qsizetype end = i + 1;
            while (end < n && text[end].isLetter())
                ++end;
            const QString cmd = text.mid(i + 1, end - (i + 1));
            if (isKnownBareLatexCommand(cmd)) {
                LatexSpeechCleaner cleaner(text);
                qsizetype pos = i;
                const QString spoken = cleaner.parseCommandAt(pos);
                appendSpaced(spoken);
                i = pos;
                continue;
            }
        }
        out += text[i++];
    }
    return out;
}

QString cleanSpeechText(const QString &markdownOrText) {
    if (markdownOrText.trimmed().isEmpty())
        return {};

    QString text = Speech::speakable(markdownOrText);
    text.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
    text.replace(QLatin1Char('\r'), QLatin1Char('\n'));
    text.remove(kSentinelOpen);
    text.remove(kSentinelClose);

    // 1. Extract and protect fenced & inline code blocks BEFORE LaTeX/HTML/Markdown cleaning
    //    so shell $var, \n escapes, C++ std::vector<int>, and raw code pipes stay intact.
    QStringList savedCode;
    text = extractCodeSpansAndFences(text, savedCode);

    // 2. Clean LaTeX expressions ($...$, $$...$$, \(...\), \[...\], and bare commands) before stripping _.
    text = cleanLatexForSpeech(text);

    // 3. Strip known HTML tags safely (preserving C++ generics & inequalities) and decode all HTML entities.
    text = stripKnownHtmlTags(text);
    text = HtmlTokenizer::decodeEntities(text);
    text.replace(QChar(0x00A0), QLatin1Char(' '));

    // 4. Markdown images & links: ![alt](url) -> alt, [label](url) -> label (linear O(N)).
    text = stripMarkdownLinks(text);

    // 5. Strip citation brackets: [1], [2, 3], [1-4], [p. 4], [pp. 12-15], [Ch. 3], [§2.1].
    static const QRegularExpression numCite(QStringLiteral("\\[\\s*\\d+(?:\\s*[-\u2013\u2014,]\\s*\\d+)*\\s*\\]"));
    static const QRegularExpression pageCite(
        QStringLiteral("\\[\\s*(?:p{1,2}\\.?|pages?|ch\\.?|chap\\.?|chapter|sec\\.?|section|\\x{00A7}|fig\\.?|eq\\.?)"
                       "\\s*[\\dIVXLCivxlc]+(?:[^\\]]{0,24})?\\]"),
        QRegularExpression::CaseInsensitiveOption);
    text.remove(numCite);
    text.remove(pageCite);

    // 6. Line-level Markdown markers (headings, blockquotes, list bullets, horizontal rules, actual tables).
    static const QRegularExpression blockquotePrefix(QStringLiteral("^[ \\t]*(?:>[ \\t]*)+"));
    static const QRegularExpression headingPrefix(QStringLiteral("^[ \\t]{0,3}#{1,6}[ \\t]+"));
    static const QRegularExpression headingSuffix(QStringLiteral("[ \\t]+#+[ \\t]*$"));
    static const QRegularExpression bulletPrefix(QStringLiteral("^[ \\t]*[-*+\u2022][ \\t]+"));
    static const QRegularExpression strayMarkers(QStringLiteral("\\*{2,}|_{2,}|~~|`+"));
    static const QRegularExpression mdEscape(QStringLiteral("\\\\([*_#\\[\\]()>~`\\\\])"));
    static const QRegularExpression multiSpace(QStringLiteral("[ \\t]+"));
    static const QRegularExpression spaceBeforePunct(QStringLiteral("[ \\t]+([,.;:!?])"));
    static const QRegularExpression openParenSpace(QStringLiteral("([(\\[])[ \\t]+"));
    static const QRegularExpression closeParenSpace(QStringLiteral("[ \\t]+([)\\]])"));

    const QStringList rawLines = text.split(QLatin1Char('\n'));
    QStringList cleanedLines;
    cleanedLines.reserve(rawLines.size());
    bool inTable = false;
    for (qsizetype row = 0; row < rawLines.size(); ++row) {
        QString line = rawLines[row];
        if (isHorizontalRuleLine(line)) {
            inTable = false;
            continue;
        }
        if (isTableSeparatorLine(line)) {
            inTable = true;
            continue;
        }
        const bool isTableHeader =
            (row + 1 < rawLines.size()) && line.contains(QLatin1Char('|')) && isTableSeparatorLine(rawLines[row + 1]);
        const bool isTableRow = isTableHeader || (inTable && line.contains(QLatin1Char('|')) && !line.trimmed().isEmpty());
        if (!isTableRow)
            inTable = false;

        line.remove(blockquotePrefix);
        line.remove(headingPrefix);
        line.remove(headingSuffix);
        line.remove(bulletPrefix);
        if (isTableRow) {
            QString trimmedPipe = line.trimmed();
            if (trimmedPipe.startsWith(QLatin1Char('|')))
                trimmedPipe.remove(0, 1);
            if (trimmedPipe.endsWith(QLatin1Char('|')))
                trimmedPipe.chop(1);
            line = trimmedPipe.replace(QLatin1Char('|'), QStringLiteral(", "));
        }
        if (line.contains(QLatin1Char('*'))) {
            line = stripPairedDelimiter(line, QLatin1Char('*'), 3, false);
            line = stripPairedDelimiter(line, QLatin1Char('*'), 2, false);
            line = stripPairedDelimiter(line, QLatin1Char('*'), 1, false);
        }
        if (line.contains(QLatin1Char('_'))) {
            line = stripPairedDelimiter(line, QLatin1Char('_'), 3, true);
            line = stripPairedDelimiter(line, QLatin1Char('_'), 2, true);
            line = stripPairedDelimiter(line, QLatin1Char('_'), 1, true);
        }
        if (line.contains(QLatin1Char('~')))
            line = stripPairedDelimiter(line, QLatin1Char('~'), 2, false);
        line.remove(strayMarkers);
        line.replace(mdEscape, QStringLiteral("\\1"));
        line.replace(multiSpace, QStringLiteral(" "));
        line.replace(spaceBeforePunct, QStringLiteral("\\1"));
        line.replace(openParenSpace, QStringLiteral("\\1"));
        line.replace(closeParenSpace, QStringLiteral("\\1"));
        line = restoreSavedCode(line, savedCode);
        line = line.trimmed();
        if (!line.isEmpty())
            cleanedLines.append(line);
    }

    return cleanedLines.join(QLatin1Char('\n')).trimmed();
}

QStringList splitOverlongSentence(const QString &sentence, qsizetype maxChars) {
    QStringList pieces;
    if (maxChars <= 0) {
        if (!sentence.trimmed().isEmpty())
            pieces.append(sentence.trimmed());
        return pieces;
    }
    if (sentence.size() <= maxChars) {
        if (!sentence.trimmed().isEmpty())
            pieces.append(sentence.trimmed());
        return pieces;
    }
    const qsizetype len = sentence.size();
    qsizetype pos = 0;
    while (pos < len) {
        qsizetype take = qMin(maxChars, len - pos);
        if (pos + take < len) {
            qsizetype cut = -1;
            for (qsizetype j = pos + take; j > pos + maxChars / 2; --j) {
                const QChar ch = sentence[j - 1];
                if (ch == QLatin1Char(';') || ch == QLatin1Char(',') || ch == QChar(0x2014) || ch == QChar(0xFF0C) ||
                    ch == QChar(0x3001)) {
                    cut = j;
                    break;
                }
            }
            if (cut < 0)
                for (qsizetype j = pos + take; j > pos + maxChars / 2; --j)
                    if (sentence[j - 1].isSpace()) {
                        cut = j;
                        break;
                    }
            if (cut > pos)
                take = cut - pos;
        }
        const QString part = sentence.mid(pos, take).trimmed();
        if (!part.isEmpty())
            pieces.append(part);
        pos += take;
        while (pos < len && sentence[pos].isSpace())
            ++pos;
    }
    return pieces;
}

}  // namespace SpeechCleaner
