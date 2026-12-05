// Liang's hyphenation, the way TeX does it, over the hyph-utf8 patterns
// served beside this file. The browser engine here ships no hyphenation
// dictionaries (CSS `hyphens: auto` does nothing), so justified text gets
// soft hyphens put in by this instead.
'use strict'

const Hyphenation = (() => {
    const SHY = '\u00AD'
    const leftMin = 2, rightMin = 3, shortest = 6
    const MAX_CACHE = 20000
    let trie = null
    let loading = null
    const exceptions = new Map()
    const cache = new Map()

    function parse(pattern) {
        const letters = []
        const points = []
        let pending = 0
        for (let i = 0; i < pattern.length; ++i) {
            const ch = pattern[i]
            if (ch >= '0' && ch <= '9') {
                pending = Number(ch)
            } else {
                points.push(pending)
                letters.push(ch)
                pending = 0
            }
        }
        points.push(pending)
        return [letters.join(''), points]
    }

    // Build a compact flat CSR typed-array trie (no 10k JS Maps or expando props).
    function build(text) {
        const tempRoot = Object.create(null)
        const POINTS = ''
        let nodeCount = 1
        let edgeCount = 0
        let valBytes = 0

        for (const line of text.split('\n')) {
            if (line.startsWith('#'))
                continue
            for (const pattern of line.trim().split(/\s+/)) {
                if (!pattern)
                    continue
                const [letters, points] = parse(pattern)
                let cur = tempRoot
                for (let i = 0; i < letters.length; ++i) {
                    const ch = letters[i]
                    let child = cur[ch]
                    if (!child) {
                        child = Object.create(null)
                        cur[ch] = child
                        ++nodeCount
                        ++edgeCount
                    }
                    cur = child
                }
                if (!cur[POINTS])
                    valBytes += 1 + points.length
                else
                    valBytes += points.length - cur[POINTS].length
                cur[POINTS] = points
            }
        }

        const edgeStart = new Uint32Array(nodeCount + 1)
        const chars = new Uint16Array(edgeCount)
        const children = new Uint32Array(edgeCount)
        const valOffset = new Int32Array(nodeCount).fill(-1)
        const valPool = new Uint8Array(Math.max(1, valBytes))

        const queue = [tempRoot]
        let edgeCursor = 0
        let valCursor = 0

        for (let id = 0; id < queue.length; ++id) {
            const cur = queue[id]
            edgeStart[id] = edgeCursor
            const pts = cur[POINTS]
            if (pts) {
                valOffset[id] = valCursor
                valPool[valCursor++] = pts.length
                for (let k = 0; k < pts.length; ++k)
                    valPool[valCursor++] = pts[k]
            }
            const keys = Object.keys(cur).filter(k => k !== POINTS).sort()
            for (let i = 0; i < keys.length; ++i) {
                const k = keys[i]
                const childId = queue.length
                queue.push(cur[k])
                chars[edgeCursor] = k.charCodeAt(0)
                children[edgeCursor] = childId
                ++edgeCursor
            }
        }
        edgeStart[nodeCount] = edgeCursor

        return { edgeStart, chars, children, valOffset, valPool }
    }

    function stepTrie(t, nodeId, code) {
        let lo = t.edgeStart[nodeId]
        let hi = t.edgeStart[nodeId + 1]
        if (hi - lo <= 8) {
            for (let i = lo; i < hi; ++i) {
                const c = t.chars[i]
                if (c === code)
                    return t.children[i]
                if (c > code)
                    return -1
            }
            return -1
        }
        --hi
        while (lo <= hi) {
            const mid = (lo + hi) >> 1
            const c = t.chars[mid]
            if (c === code)
                return t.children[mid]
            if (c < code)
                lo = mid + 1
            else
                hi = mid - 1
        }
        return -1
    }

    function readExceptions(text) {
        exceptions.clear()
        for (const line of text.split('\n')) {
            if (line.startsWith('#'))
                continue
            for (const entry of line.trim().split(/\s+/))
                if (entry)
                    exceptions.set(entry.replace(/-/g, '').toLowerCase(), entry.split('-'))
        }
    }

    // Patterns exist for English only, for now; explicitly non-English or
    // undeclared languages skip English hyphenation rather than inserting
    // wrong breaks.
    function load(language) {
        const lang = typeof language === 'string' ? language.trim() : ''
        if (!/^(?:en|eng)(?:$|[-_])/i.test(lang))
            return Promise.resolve(false)
        if (trie)
            return Promise.resolve(true)
        if (!loading) {
            const fetchText = url => fetch(url).then(r => {
                if (!r || r.ok === false)
                    throw new Error('Failed to load hyphenation data: ' + url)
                return r.text()
            })
            loading = Promise.all([
                fetchText('hyph-en-us.pat.txt'),
                fetchText('hyph-en-us.hyp.txt'),
            ]).then(([patterns, hyp]) => {
                trie = build(patterns)
                readExceptions(hyp)
                loading = null
                return true
            }).catch(() => {
                loading = null
                return false
            })
        }
        return loading
    }

    // The word's pieces between permitted break points.
    function pieces(word) {
        if (!trie)
            return [word]
        const lower = word.toLowerCase()
        // Guard length-expanding case folds such as Turkish 'İ' -> 'i\u0307'.
        if (lower.length !== word.length)
            return [word]
        if (exceptions.has(lower)) {
            const parts = exceptions.get(lower)
            let at = 0
            return parts.map(part => {
                const piece = word.slice(at, at + part.length)
                at += part.length
                return piece
            })
        }
        const w = '.' + lower + '.'
        const points = new Uint8Array(w.length + 1)
        const t = trie
        const valOffset = t.valOffset
        const valPool = t.valPool
        for (let i = 0; i < w.length; ++i) {
            let nodeId = 0
            for (let j = i; j < w.length; ++j) {
                nodeId = stepTrie(t, nodeId, w.charCodeAt(j))
                if (nodeId < 0)
                    break
                const off = valOffset[nodeId]
                if (off >= 0) {
                    const len = valPool[off]
                    for (let k = 0; k < len; ++k) {
                        const value = valPool[off + 1 + k]
                        if (value > points[i + k])
                            points[i + k] = value
                    }
                }
            }
        }
        const result = []
        let start = 0
        for (let i = leftMin; i <= word.length - rightMin; ++i) {
            if ((points[i + 1] & 1) === 1) {
                result.push(word.slice(start, i))
                start = i
            }
        }
        result.push(word.slice(start))
        return result
    }

    function word(text) {
        if (!trie || text.length < shortest || text.includes(SHY) || /['\u2019]/.test(text))
            return text
        let hyphenated = cache.get(text)
        if (hyphenated !== undefined) {
            // True LRU: refresh recency on cache hit.
            cache.delete(text)
            cache.set(text, hyphenated)
            return hyphenated
        }
        hyphenated = pieces(text).join(SHY)
        if (cache.size >= MAX_CACHE)
            cache.delete(cache.keys().next().value)
        cache.set(text, hyphenated)
        return hyphenated
    }

    // Soft hyphens into every long word of a text node, in place.
    // Match apostrophe- and SHY-joined tokens whole so contractions like
    // "couldn't" and words already containing an author soft hyphen are left
    // untouched without aborting hyphenation of the rest of the text node.
    const words = /[A-Za-zÀ-ɏ\u00AD]+(?:['\u2019][A-Za-zÀ-ɏ\u00AD]+)*/g
    function node(textNode) {
        const text = textNode.data
        if (text.length < shortest)
            return
        const replaced = text.replace(words, word)
        if (replaced !== text)
            textNode.data = replaced
    }

    return { load, node, word, pieces }
})()

if (typeof module !== 'undefined')
    module.exports = Hyphenation
