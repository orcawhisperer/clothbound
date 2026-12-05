#include "formats/htmltokenizer.h"

#include <QHash>
#include <QRegularExpression>
#include <QStringDecoder>

namespace {
const QHash<QLatin1StringView, char32_t> &namedEntities() {
    static const QHash<QLatin1StringView, char32_t> table = [] {
        QHash<QLatin1StringView, char32_t> t;
        t.reserve(460);
        // Latin-1, in code point order from U+00A0.
        static const char *const latin1[] = {
            "nbsp", "iexcl", "cent", "pound", "curren", "yen", "brvbar", "sect", "uml", "copy", "ordf",
            "laquo", "not", "shy", "reg", "macr", "deg", "plusmn", "sup2", "sup3", "acute", "micro",
            "para", "middot", "cedil", "sup1", "ordm", "raquo", "frac14", "frac12", "frac34", "iquest",
            "Agrave", "Aacute", "Acirc", "Atilde", "Auml", "Aring", "AElig", "Ccedil", "Egrave", "Eacute",
            "Ecirc", "Euml", "Igrave", "Iacute", "Icirc", "Iuml", "ETH", "Ntilde", "Ograve", "Oacute",
            "Ocirc", "Otilde", "Ouml", "times", "Oslash", "Ugrave", "Uacute", "Ucirc", "Uuml", "Yacute",
            "THORN", "szlig", "agrave", "aacute", "acirc", "atilde", "auml", "aring", "aelig", "ccedil",
            "egrave", "eacute", "ecirc", "euml", "igrave", "iacute", "icirc", "iuml", "eth", "ntilde",
            "ograve", "oacute", "ocirc", "otilde", "ouml", "divide", "oslash", "ugrave", "uacute", "ucirc",
            "uuml", "yacute", "thorn", "yuml"};
        for (int i = 0; i < 96; ++i)
            t.insert(QLatin1StringView(latin1[i]), char32_t(0xA0 + i));
        // Greek, capitals then small letters, in code point order.
        static const char *const greekUpper[] = {"Alpha", "Beta", "Gamma", "Delta", "Epsilon", "Zeta",
                                                 "Eta", "Theta", "Iota", "Kappa", "Lambda", "Mu", "Nu", "Xi",
                                                 "Omicron", "Pi", "Rho", nullptr, "Sigma", "Tau", "Upsilon",
                                                 "Phi", "Chi", "Psi", "Omega"};
        static const char *const greekLower[] = {"alpha", "beta", "gamma", "delta", "epsilon", "zeta",
                                                 "eta", "theta", "iota", "kappa", "lambda", "mu", "nu", "xi",
                                                 "omicron", "pi", "rho", "sigmaf", "sigma", "tau", "upsilon",
                                                 "phi", "chi", "psi", "omega"};
        for (int i = 0; i < 25; ++i) {
            if (greekUpper[i])
                t.insert(QLatin1StringView(greekUpper[i]), char32_t(0x391 + i));
            t.insert(QLatin1StringView(greekLower[i]), char32_t(0x3B1 + i));
        }
        static constexpr QPair<const char *, char32_t> rest[] = {
            {"quot", 34}, {"amp", 38}, {"apos", 39}, {"lt", 60}, {"gt", 62},
            {"OElig", 338}, {"oelig", 339}, {"Scaron", 352}, {"scaron", 353}, {"Yuml", 376},
            {"fnof", 402}, {"circ", 710}, {"tilde", 732}, {"thetasym", 977}, {"upsih", 978}, {"piv", 982},
            {"ensp", 8194}, {"emsp", 8195}, {"numsp", 8199}, {"puncsp", 8200}, {"thinsp", 8201},
            {"hairsp", 8202}, {"ZeroWidthSpace", 8203}, {"zwnj", 8204}, {"zwj", 8205}, {"lrm", 8206},
            {"rlm", 8207}, {"hyphen", 8208}, {"dash", 8208}, {"ndash", 8211}, {"mdash", 8212},
            {"horbar", 8213}, {"lsquo", 8216}, {"rsquo", 8217}, {"sbquo", 8218}, {"ldquo", 8220},
            {"rdquo", 8221}, {"bdquo", 8222}, {"dagger", 8224}, {"Dagger", 8225}, {"bull", 8226},
            {"nldr", 8229}, {"hellip", 8230}, {"permil", 8240}, {"prime", 8242}, {"Prime", 8243},
            {"lsaquo", 8249}, {"rsaquo", 8250}, {"oline", 8254}, {"frasl", 8260}, {"euro", 8364},
            {"image", 8465}, {"weierp", 8472}, {"real", 8476}, {"trade", 8482}, {"alefsym", 8501},
            {"larr", 8592}, {"uarr", 8593}, {"rarr", 8594}, {"darr", 8595}, {"harr", 8596},
            {"crarr", 8629}, {"lArr", 8656}, {"uArr", 8657}, {"rArr", 8658}, {"dArr", 8659},
            {"hArr", 8660}, {"forall", 8704}, {"part", 8706}, {"exist", 8707}, {"empty", 8709},
            {"nabla", 8711}, {"isin", 8712}, {"notin", 8713}, {"ni", 8715}, {"prod", 8719},
            {"sum", 8721}, {"minus", 8722}, {"lowast", 8727}, {"radic", 8730}, {"prop", 8733},
            {"infin", 8734}, {"ang", 8736}, {"and", 8743}, {"or", 8744}, {"cap", 8745}, {"cup", 8746},
            {"int", 8747}, {"there4", 8756}, {"sim", 8764}, {"cong", 8773}, {"asymp", 8776},
            {"ne", 8800}, {"equiv", 8801}, {"le", 8804}, {"ge", 8805}, {"sub", 8834}, {"sup", 8835},
            {"nsub", 8836}, {"sube", 8838}, {"supe", 8839}, {"oplus", 8853}, {"otimes", 8855},
            {"perp", 8869}, {"sdot", 8901}, {"lceil", 8968}, {"rceil", 8969}, {"lfloor", 8970},
            {"rfloor", 8971}, {"lang", 9001}, {"rang", 9002}, {"loz", 9674}, {"spades", 9824},
            {"clubs", 9827}, {"hearts", 9829}, {"diams", 9830}, {"half", 189}, {"centerdot", 183},
            // Common HTML5 math, physics, and typography entities.
            {"QUOT", 34}, {"AMP", 38}, {"LT", 60}, {"GT", 62}, {"COPY", 169}, {"REG", 174}, {"TRADE", 8482},
            {"Tab", 9}, {"NewLine", 10}, {"NonBreakingSpace", 0x00A0}, {"ThinSpace", 0x2009},
            {"VeryThinSpace", 0x200A}, {"MediumSpace", 0x205F}, {"NoBreak", 0x2060},
            {"emsp13", 0x2004}, {"emsp14", 0x2005},
            {"OpenCurlyQuote", 0x2018}, {"CloseCurlyQuote", 0x2019},
            {"OpenCurlyDoubleQuote", 0x201C}, {"CloseCurlyDoubleQuote", 0x201D},
            {"lsquor", 0x201A}, {"rsquor", 0x2019}, {"ldquor", 0x201E}, {"rdquor", 0x201D},
            {"mldr", 0x2026}, {"vellip", 0x22EE}, {"ctdot", 0x22EF}, {"utdot", 0x22F0}, {"dtdot", 0x22F1},
            {"excl", 0x0021}, {"num", 0x0023}, {"dollar", 0x0024}, {"percnt", 0x0025},
            {"lpar", 0x0028}, {"rpar", 0x0029}, {"ast", 0x002A}, {"midast", 0x002A},
            {"plus", 0x002B}, {"comma", 0x002C}, {"period", 0x002E}, {"sol", 0x002F},
            {"colon", 0x003A}, {"semi", 0x003B}, {"equals", 0x003D}, {"quest", 0x003F}, {"commat", 0x0040},
            {"lbrack", 0x005B}, {"lsqb", 0x005B}, {"bsol", 0x005C}, {"rbrack", 0x005D}, {"rsqb", 0x005D},
            {"Hat", 0x005E}, {"lowbar", 0x005F}, {"grave", 0x0060},
            {"lbrace", 0x007B}, {"lcub", 0x007B}, {"vert", 0x007C}, {"verbar", 0x007C},
            {"rbrace", 0x007D}, {"rcub", 0x007D},
            {"hbar", 0x210F}, {"hslash", 0x210F}, {"plankv", 0x210F}, {"ell", 0x2113},
            {"Re", 0x211C}, {"Im", 0x2111}, {"wp", 0x2118}, {"aleph", 0x2135}, {"angst", 0x00C5},
            {"naturals", 0x2115}, {"Nopf", 0x2115}, {"integers", 0x2124}, {"Zopf", 0x2124},
            {"rationals", 0x211A}, {"Qopf", 0x211A}, {"reals", 0x211D}, {"Ropf", 0x211D},
            {"complexes", 0x2102}, {"Copf", 0x2102}, {"primes", 0x2119}, {"Popf", 0x2119},
            {"varepsilon", 0x03B5}, {"epsi", 0x03B5}, {"epsiv", 0x03F5}, {"straightepsilon", 0x03F5},
            {"varphi", 0x03C6}, {"phiv", 0x03D5}, {"vartheta", 0x03D1}, {"thetav", 0x03D1},
            {"varrho", 0x03F1}, {"rhov", 0x03F1}, {"varkappa", 0x03F0}, {"kappav", 0x03F0},
            {"varsigma", 0x03C2}, {"sigmav", 0x03C2},
            {"pm", 0x00B1}, {"PlusMinus", 0x00B1}, {"mp", 0x2213}, {"mnplus", 0x2213}, {"MinusPlus", 0x2213},
            {"cdot", 0x00B7}, {"compfn", 0x2218}, {"lnot", 0x00AC}, {"wedge", 0x2227}, {"vee", 0x2228},
            {"partial", 0x2202}, {"emptyset", 0x2205}, {"varnothing", 0x2205},
            {"in", 0x2208}, {"element", 0x2208}, {"sqrt", 0x221A}, {"propto", 0x221D}, {"infty", 0x221E},
            {"mid", 0x2223}, {"therefore", 0x2234}, {"because", 0x2235}, {"approx", 0x2248},
            {"neq", 0x2260}, {"nequiv", 0x2262}, {"leq", 0x2264}, {"geq", 0x2265},
            {"ll", 0x226A}, {"gg", 0x226B}, {"subset", 0x2282}, {"supset", 0x2283},
            {"subseteq", 0x2286}, {"supseteq", 0x2287},
            {"leftarrow", 0x2190}, {"rightarrow", 0x2192}, {"leftrightarrow", 0x2194}, {"mapsto", 0x21A6},
            {"Leftarrow", 0x21D0}, {"Rightarrow", 0x21D2}, {"Leftrightarrow", 0x21D4}, {"iff", 0x21D4},
            {"Vert", 0x2016}, {"Verbar", 0x2016}, {"langle", 0x27E8}, {"rangle", 0x27E9},
            {"check", 0x2713}, {"cross", 0x2717}, {"starf", 0x2605}, {"star", 0x2606},
            {"flat", 0x266D}, {"natur", 0x266E}, {"sharp", 0x266F},
            {"frac13", 0x2153}, {"frac23", 0x2154}, {"frac15", 0x2155}, {"frac25", 0x2156},
            {"frac35", 0x2157}, {"frac45", 0x2158}, {"frac16", 0x2159}, {"frac56", 0x215A},
            {"frac18", 0x215B}, {"frac38", 0x215C}, {"frac58", 0x215D}, {"frac78", 0x215E},
        };
        for (const auto &[name, code] : rest)
            t.insert(QLatin1StringView(name), code);
        return t;
    }();
    return table;
}

// Browsers read &#128;–&#159; as the Windows-1252 characters those bytes
// stood for (curly quotes, dashes), which is what the book meant.
char32_t windows1252(char32_t code) {
    static const char16_t map[32] = {0x20AC, 0x81, 0x201A, 0x0192, 0x201E, 0x2026, 0x2020, 0x2021,
                                     0x02C6, 0x2030, 0x0160, 0x2039, 0x0152, 0x8D, 0x017D, 0x8F,
                                     0x90, 0x2018, 0x2019, 0x201C, 0x201D, 0x2022, 0x2013, 0x2014,
                                     0x02DC, 0x2122, 0x0161, 0x203A, 0x0153, 0x9D, 0x017E, 0x0178};
    return code >= 0x80 && code <= 0x9F ? map[code - 0x80] : code;
}

bool isNameStart(QChar c) { return c.isLetter() || c == '_' || c == ':'; }
bool isSpace(QChar c) { return c == ' ' || c == '\n' || c == '\t' || c == '\r' || c == '\f'; }
bool matchesPrefixed(QStringView key, QStringView wanted) {
    return key.size() > wanted.size() && key[key.size() - wanted.size() - 1] == QLatin1Char(':') && key.endsWith(wanted);
}
}

QString HtmlToken::attribute(const QString &wanted) const {
    for (const auto &[key, value] : attributes)
        if (key == wanted)
            return value;
    return {};
}

QString HtmlTokenizer::decodeEntities(QStringView text) {
    const qsizetype amp = text.indexOf('&');
    if (amp < 0)
        return text.toString();
    QString out;
    out.reserve(text.size());
    out.append(text.left(amp));
    const auto &table = namedEntities();
    for (qsizetype i = amp; i < text.size(); ++i) {
        const QChar c = text[i];
        if (c != '&') {
            out.append(c);
            continue;
        }
        // Entity names are short; looking only a little ahead keeps text full
        // of bare ampersands linear.
        qsizetype semicolon = -1;
        for (qsizetype j = i + 1; j < text.size() && j - i <= 40; ++j) {
            if (text[j] == ';') {
                semicolon = j;
                break;
            }
            if (!text[j].isLetterOrNumber() && text[j] != '#')
                break;
        }
        if (semicolon < 0) {
            out.append(c);
            continue;
        }
        const QStringView name = text.mid(i + 1, semicolon - i - 1);
        char32_t code = 0;
        bool found = false;
        if (name.startsWith('#')) {
            bool ok = false;
            const bool hex = name.size() > 1 && (name[1] == 'x' || name[1] == 'X');
            const uint value = name.mid(hex ? 2 : 1).toUInt(&ok, hex ? 16 : 10);
            if (ok) {
                code = windows1252(value);
                if (code == 0 || code > 0x10FFFF || (code >= 0xD800 && code <= 0xDFFF))
                    code = 0xFFFD;
                found = true;
            }
        } else if (!name.isEmpty() && name.size() <= 40) {
            char ascii[40];
            bool isAscii = true;
            for (qsizetype k = 0; k < name.size(); ++k) {
                const char16_t u = name[k].unicode();
                if (u > 0x7F) {
                    isAscii = false;
                    break;
                }
                ascii[k] = static_cast<char>(u);
            }
            if (isAscii) {
                const auto it = table.constFind(QLatin1StringView(ascii, name.size()));
                if (it != table.cend()) {
                    code = *it;
                    found = true;
                }
            }
        }
        if (!found) {
            out.append(c);
            continue;
        }
        if (code <= 0xFFFF) {
            out.append(QChar(static_cast<char16_t>(code)));
        } else {
            out.append(QChar::highSurrogate(code));
            out.append(QChar::lowSurrogate(code));
        }
        i = semicolon;
    }
    return out;
}

QString HtmlTokenizer::decodeDocument(const QByteArray &bytes) {
    QString text;
    auto normalize = [](QString s) {
        if (s.contains('\r')) {
            s.replace(QStringLiteral("\r\n"), QStringLiteral("\n"));
            s.replace('\r', '\n');
        }
        return s;
    };
    if (bytes.startsWith("\xEF\xBB\xBF"))
        return normalize(QString::fromUtf8(bytes.mid(3)));
    if (bytes.startsWith("\xFF\xFE") || bytes.startsWith("\xFE\xFF")) {
        QStringDecoder utf16(bytes.startsWith("\xFF\xFE") ? QStringDecoder::Utf16LE : QStringDecoder::Utf16BE);
        return normalize(utf16(bytes.mid(2)));
    }

    static const QRegularExpression xmlDeclared(
        R"re(<\?xml\b[^>]*\bencoding\s*=\s*["']\s*([A-Za-z0-9_.:\-]+)\s*["'])re",
        QRegularExpression::CaseInsensitiveOption);
    static const QRegularExpression metaDeclared(
        R"re(<meta\b[^>]*\bcharset\s*=\s*["']?\s*([A-Za-z0-9_.:\-]+))re",
        QRegularExpression::CaseInsensitiveOption);
    const QString head = QString::fromLatin1(bytes.left(2048));
    QRegularExpressionMatch match = xmlDeclared.match(head);
    if (!match.hasMatch())
        match = metaDeclared.match(head);
    if (match.hasMatch()) {
        const QString name = match.captured(1).toLower();
        if (name != "utf-8" && name != "utf8") {
            QStringDecoder decoder(name.toLatin1().constData());
            if (decoder.isValid())
                return normalize(decoder(bytes));
        }
    }
    QStringDecoder utf8(QStringDecoder::Utf8);
    text = utf8(bytes);
    if (utf8.hasError()) {
        QStringDecoder cp1252("windows-1252");
        text = cp1252.isValid() ? cp1252(bytes) : QString::fromLatin1(bytes);
    }
    return normalize(text);
}

HtmlToken HtmlTokenizer::next() {
    const qsizetype length = m_source.size();
    if (m_pos >= length)
        return {};

    // Script and style hold raw text up to their own end tag.
    if (!m_rawTextEnd.isEmpty()) {
        HtmlToken token;
        token.type = HtmlToken::Text;
        const QString closing = QStringLiteral("</") + m_rawTextEnd;
        qsizetype end = -1;
        for (qsizetype from = m_pos; from < length;) {
            const qsizetype hit = m_source.indexOf(closing, from, Qt::CaseInsensitive);
            if (hit < 0)
                break;
            const qsizetype after = hit + closing.size();
            if (after >= length || isSpace(m_source[after]) || m_source[after] == '>' || m_source[after] == '/') {
                end = hit;
                break;
            }
            from = after;
        }
        const qsizetype stop = end < 0 ? length : end;
        token.text = m_source.mid(m_pos, stop - m_pos);
        m_pos = stop;
        m_rawTextEnd.clear();
        return token;
    }

    while (m_pos < length && m_source[m_pos] == '<') {
        const QStringView rest = QStringView(m_source).mid(m_pos);
        if (rest.startsWith(QStringLiteral("<!--"))) {
            const qsizetype end = m_source.indexOf(QStringLiteral("-->"), m_pos + 4);
            m_pos = end < 0 ? length : end + 3;
            continue;
        }
        if (rest.startsWith(QStringLiteral("<![CDATA["))) {
            const qsizetype end = m_source.indexOf(QStringLiteral("]]>"), m_pos + 9);
            HtmlToken token;
            token.type = HtmlToken::Text;
            token.text = m_source.mid(m_pos + 9, (end < 0 ? length : end) - m_pos - 9);
            m_pos = end < 0 ? length : end + 3;
            return token;
        }
        if (rest.startsWith(QStringLiteral("<?"))) {
            const qsizetype piEnd = m_source.indexOf(QStringLiteral("?>"), m_pos + 2);
            if (piEnd >= 0) {
                m_pos = piEnd + 2;
            } else {
                const qsizetype end = m_source.indexOf('>', m_pos + 2);
                m_pos = end < 0 ? length : end + 1;
            }
            continue;
        }
        if (rest.startsWith(QStringLiteral("<!"))) {
            // Skip declarations including DOCTYPE internal DTD subsets ([...]).
            qsizetype p = m_pos + 2;
            int brackets = 0;
            QChar quote;
            while (p < length) {
                const QChar ch = m_source[p++];
                if (!quote.isNull()) {
                    if (ch == quote)
                        quote = QChar();
                } else if (ch == '"' || ch == '\'') {
                    quote = ch;
                } else if (ch == '[') {
                    ++brackets;
                } else if (ch == ']' && brackets > 0) {
                    --brackets;
                } else if (ch == '>' && brackets == 0) {
                    break;
                }
            }
            m_pos = p;
            continue;
        }
        if (rest.size() > 1 && (rest[1] == '/' || isNameStart(rest[1])))
            return readTag();
        break;  // A lone "<" in text, such as "a < b".
    }
    if (m_pos >= length)
        return {};
    return readText();
}

HtmlToken HtmlTokenizer::readText() {
    const qsizetype length = m_source.size();
    qsizetype end = m_pos;
    // Step over a leading "<" that didn't start a tag, then run to the next.
    if (m_source[end] == '<')
        ++end;
    while (end < length) {
        end = m_source.indexOf('<', end);
        if (end < 0) {
            end = length;
            break;
        }
        if (end + 1 < length && (m_source[end + 1] == '/' || m_source[end + 1] == '!' ||
                                 m_source[end + 1] == '?' || isNameStart(m_source[end + 1])))
            break;
        ++end;
    }
    HtmlToken token;
    token.type = HtmlToken::Text;
    token.text = decodeEntities(QStringView(m_source).mid(m_pos, end - m_pos));
    m_pos = end;
    return token;
}

HtmlToken HtmlTokenizer::readTag() {
    const qsizetype length = m_source.size();
    HtmlToken token;
    qsizetype i = m_pos + 1;
    if (m_source[i] == '/') {
        token.type = HtmlToken::EndTag;
        ++i;
    } else {
        token.type = HtmlToken::StartTag;
    }
    const qsizetype nameStart = i;
    while (i < length && !isSpace(m_source[i]) && m_source[i] != '>' && m_source[i] != '/')
        ++i;
    token.name = m_source.mid(nameStart, i - nameStart).toLower();

    while (i < length) {
        while (i < length && isSpace(m_source[i]))
            ++i;
        if (i >= length)
            break;
        if (m_source[i] == '>') {
            ++i;
            break;
        }
        if (m_source[i] == '/') {
            token.selfClosing = true;
            ++i;
            continue;
        }
        const qsizetype attrStart = i;
        while (i < length && !isSpace(m_source[i]) && m_source[i] != '=' && m_source[i] != '>' &&
               !(m_source[i] == '/' && i + 1 < length && m_source[i + 1] == '>'))
            ++i;
        const QString attrName = m_source.mid(attrStart, i - attrStart).toLower();
        while (i < length && isSpace(m_source[i]))
            ++i;
        QString value;
        if (i < length && m_source[i] == '=') {
            ++i;
            while (i < length && isSpace(m_source[i]))
                ++i;
            if (i < length && (m_source[i] == '"' || m_source[i] == '\'')) {
                const QChar quote = m_source[i];
                const qsizetype end = m_source.indexOf(quote, i + 1);
                const qsizetype stop = end < 0 ? length : end;
                value = decodeEntities(QStringView(m_source).mid(i + 1, stop - i - 1));
                i = stop + 1;
            } else {
                const qsizetype valueStart = i;
                while (i < length && !isSpace(m_source[i]) && m_source[i] != '>' &&
                       !(m_source[i] == '/' && i + 1 < length && m_source[i + 1] == '>'))
                    ++i;
                value = decodeEntities(QStringView(m_source).mid(valueStart, i - valueStart));
            }
        }
        if (!attrName.isEmpty() && token.type == HtmlToken::StartTag)
            token.attributes.append({attrName, value});
    }
    m_pos = qMin(i, length);
    if (token.type == HtmlToken::StartTag && !token.selfClosing) {
        const QString local = token.localName();
        if (local == "script" || local == "style")
            m_rawTextEnd = token.name;
    }
    return token;
}

QString HtmlNode::attribute(const QString &wanted) const {
    for (const auto &[key, value] : attributes)
        if (key == wanted)
            return value;
    if (!wanted.contains(QLatin1Char(':')))
        for (const auto &[key, value] : attributes)
            if (matchesPrefixed(key, wanted))
                return value;
    return {};
}

bool HtmlNode::hasAttribute(const QString &wanted) const {
    const bool allowPrefixed = !wanted.contains(QLatin1Char(':'));
    for (const auto &[key, value] : attributes)
        if (key == wanted || (allowPrefixed && matchesPrefixed(key, wanted)))
            return true;
    return false;
}

QList<const HtmlNode *> HtmlNode::elements(const QString &local) const {
    QList<const HtmlNode *> found;
    std::vector<const HtmlNode *> stack;
    for (auto it = children.rbegin(); it != children.rend(); ++it)
        stack.push_back(it->get());
    while (!stack.empty()) {
        const HtmlNode *node = stack.back();
        stack.pop_back();
        if (node->isText())
            continue;
        if (local.isEmpty() || node->localName() == local)
            found.append(node);
        for (auto it = node->children.rbegin(); it != node->children.rend(); ++it)
            stack.push_back(it->get());
    }
    return found;
}

const HtmlNode *HtmlNode::first(const QString &local) const {
    std::vector<const HtmlNode *> stack;
    for (auto it = children.rbegin(); it != children.rend(); ++it)
        stack.push_back(it->get());
    while (!stack.empty()) {
        const HtmlNode *node = stack.back();
        stack.pop_back();
        if (node->isText())
            continue;
        if (node->localName() == local)
            return node;
        for (auto it = node->children.rbegin(); it != node->children.rend(); ++it)
            stack.push_back(it->get());
    }
    return nullptr;
}

QList<const HtmlNode *> HtmlNode::childElements(const QString &local) const {
    QList<const HtmlNode *> found;
    for (const auto &child : children)
        if (!child->isText() && (local.isEmpty() || child->localName() == local))
            found.append(child.get());
    return found;
}

HtmlNode::~HtmlNode() {
    std::vector<std::unique_ptr<HtmlNode>> pending;
    pending.reserve(children.size());
    for (auto &child : children)
        pending.push_back(std::move(child));
    children.clear();
    while (!pending.empty()) {
        std::unique_ptr<HtmlNode> node = std::move(pending.back());
        pending.pop_back();
        if (!node)
            continue;
        for (auto &child : node->children)
            pending.push_back(std::move(child));
        node->children.clear();
    }
}

QString HtmlNode::textContent() const {
    if (isText())
        return text;
    QString out;
    std::vector<const HtmlNode *> stack;
    for (auto it = children.rbegin(); it != children.rend(); ++it)
        stack.push_back(it->get());
    while (!stack.empty()) {
        const HtmlNode *node = stack.back();
        stack.pop_back();
        if (node->isText()) {
            out += node->text;
            continue;
        }
        for (auto it = node->children.rbegin(); it != node->children.rend(); ++it)
            stack.push_back(it->get());
    }
    return out;
}

namespace Html {
bool isVoidElement(const QString &local) {
    static const QStringList voids{"area", "base", "br", "col", "embed", "hr", "img", "input",
                                   "link", "meta", "param", "source", "track", "wbr"};
    return voids.contains(local);
}

std::unique_ptr<HtmlNode> parse(const QString &source, bool html) {
    constexpr std::size_t maxNestingDepth = 512;
    auto root = std::make_unique<HtmlNode>();
    root->name = "#document";
    std::vector<HtmlNode *> stack{root.get()};
    HtmlTokenizer tokenizer(source);
    for (HtmlToken token = tokenizer.next(); token.type != HtmlToken::End; token = tokenizer.next()) {
        HtmlNode *top = stack.back();
        if (token.type == HtmlToken::Text) {
            if (!top->children.empty() && top->children.back()->isText()) {
                top->children.back()->text += token.text;
                continue;
            }
            auto node = std::make_unique<HtmlNode>();
            node->text = token.text;
            node->parent = top;
            top->children.push_back(std::move(node));
        } else if (token.type == HtmlToken::StartTag) {
            auto node = std::make_unique<HtmlNode>();
            node->name = token.name;
            node->attributes = token.attributes;
            node->parent = top;
            HtmlNode *raw = node.get();
            top->children.push_back(std::move(node));
            if (!token.selfClosing && !(html && isVoidElement(token.localName())) && stack.size() < maxNestingDepth)
                stack.push_back(raw);
        } else if (token.type == HtmlToken::EndTag) {
            // Close the nearest open element of that name; an end tag with no
            // open match is ignored, as browsers do.
            for (auto it = stack.size(); it > 1; --it)
                if (stack[it - 1]->name == token.name || stack[it - 1]->localName() == token.localName()) {
                    stack.resize(it - 1);
                    break;
                }
        }
    }
    return root;
}

std::unique_ptr<HtmlNode> parse(const QByteArray &bytes, bool html) {
    return parse(HtmlTokenizer::decodeDocument(bytes), html);
}
}
