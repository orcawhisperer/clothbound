// Clothbound's reading surface. It shows one chapter at a time in a sandboxed
// frame and lays it out in pages with CSS columns: one or two per screen,
// turned by moving the frame's scroll position a screen at a time.
//
// Positions are character offsets into the chapter's text, counted the way
// Clothbound's C++ counts them (EpubBook::extractText): every text node of the
// body in document order, outside script and style, without soft hyphens.
// Saved places, search hits, highlights, and narration all use them.
//
// The window drives it through `window.clothbound`; it reports back to `bridge`
// (the Reader object) over the web channel.
'use strict'

const clothbound = (() => {
    const SHY = '­'
    const OPS = 'http://www.idpf.org/2007/ops'
    const XLINK = 'http://www.w3.org/1999/xlink'

    const state = {
        bridge: null,
        book: null,
        style: null,
        chapter: -1,
        page: 0,
        pages: 1,
        rtl: false,
        vertical: '',
        geometry: null,
        stageWidth: 0,
        stageHeight: 0,
        nudgeGuardUntil: 0,
        index: null,
        labels: [],
        location: null,
        history: [],
        forward: [],
        justJumped: false,
        prefetched: new Set(),
        hyphenatedNodes: new Map(),
        animation: null,
        chapterAnim: null,
        warm: null,
        warmGen: 0,
        warmTimer: 0,
        loadGen: 0,
        speakGen: 0,
        foundGen: 0,
        pendingChapterDelta: 0,
        chapterDrainQueued: false,
        lastTurnAt: 0,
        navBusy: 0,
        queue: Promise.resolve(),
        hyphenation: false,
        note: null,
    }
    const FRAME_LOAD_TIMEOUT_MS = 10000
    const pendingFrameLoads = new Map()
    const frameGen = new WeakMap()
    const docStyles = new WeakMap()
    const docSavedInline = new WeakMap()

    function bumpFrameGen(targetFrame) {
        if (!targetFrame)
            return 0
        const next = (frameGen.get(targetFrame) || 0) + 1
        frameGen.set(targetFrame, next)
        return next
    }

    function safeDecodeURI(text) {
        if (typeof text !== 'string')
            return ''
        try {
            return decodeURIComponent(text)
        } catch (e) {
            return text
        }
    }

    function sanitizeFontFamily(font) {
        if (typeof font !== 'string')
            return ''
        const trimmed = font.trim()
        if (!trimmed || trimmed === 'publisher' || trimmed.length > 80)
            return ''
        if (!/^[\p{L}\p{N} ._-]{1,80}$/u.test(trimmed))
            return ''
        return trimmed
    }

    function alignSurrogateStart(data, index) {
        if (index > 0 && index < data.length) {
            const code = data.charCodeAt(index)
            const prev = data.charCodeAt(index - 1)
            if (code >= 0xDC00 && code <= 0xDFFF && prev >= 0xD800 && prev <= 0xDBFF)
                return index - 1
        }
        return index
    }

    function codePointWidth(data, index) {
        if (index >= 0 && index + 1 < data.length) {
            const hi = data.charCodeAt(index)
            const lo = data.charCodeAt(index + 1)
            if (hi >= 0xD800 && hi <= 0xDBFF && lo >= 0xDC00 && lo <= 0xDFFF)
                return 2
        }
        return 1
    }

    function cancelFrameLoad(targetFrame) {
        if (!targetFrame)
            return
        const cancel = pendingFrameLoads.get(targetFrame)
        if (cancel)
            cancel()
    }

    function cancelAllFrameLoads() {
        for (const cancel of [...pendingFrameLoads.values()])
            cancel()
    }

    let activeFrameEl = null
    let standbyFrameEl = null
    function initFrames() {
        if (!activeFrameEl)
            activeFrameEl = document.getElementById('book')
        if (!standbyFrameEl)
            standbyFrameEl = document.getElementById('book-back')
    }
    const stage = () => document.getElementById('stage')
    const viewport = () => document.getElementById('viewport')
    const frame = () => {
        initFrames()
        return activeFrameEl
    }
    const standby = () => {
        initFrames()
        return standbyFrameEl
    }
    const overlay = () => document.getElementById('overlay')
    const chapterDocument = () => frame().contentDocument
    const clamp = (value, low, high) => Math.max(low, Math.min(high, value))
    const sessionId = () => (state.book && state.book.session) || 0
    const escapeAttr = text => String(text).replace(/&/g, '&amp;').replace(/"/g, '&quot;').replace(/</g, '&lt;').replace(/>/g, '&gt;')
    const isReducedMotion = () => !!(state.style && state.style.reducedMotion) || matchMedia('(prefers-reduced-motion: reduce)').matches
    const easeTurn = t => 1 - Math.pow(1 - t, 3.6)

    function emitPageTurn(direction) {
        if (state.bridge && state.bridge.notifyPageTurn)
            state.bridge.notifyPageTurn(direction >= 0 ? 1 : -1)
    }

    function canScrollToPage(page) {
        const g = state.geometry
        const el = scroller()
        if (!g || !el)
            return false
        const horizontal = !g.scroll || g.vertical
        const target = horizontal && state.rtl ? -(page * g.step) : page * g.step
        const now = horizontal ? el.scrollLeft : el.scrollTop
        const span = horizontal ? (el.scrollWidth || 0) : (el.scrollHeight || 0)
        const view = horizontal ? (el.clientWidth || 0) : (el.clientHeight || 0)
        if (span > 0 && view > 0) {
            const maxAbs = Math.max(0, span - view)
            const clamped = horizontal && state.rtl
                ? -Math.min(Math.abs(target), maxAbs)
                : Math.min(target, maxAbs)
            return Math.abs(clamped - now) >= 1
        }
        return Math.abs(target - now) >= 1
    }

    function setTurningMask(on) {
        const vp = viewport()
        if (!vp || !vp.classList)
            return
        if (on)
            vp.classList.add('turning')
        else
            vp.classList.remove('turning')
    }

    function clearFrameVisual(f) {
        if (!f)
            return
        if (f.style) {
            f.style.transform = ''
            f.style.opacity = ''
            f.style.willChange = ''
        }
        if (f.classList) {
            f.classList.remove('outgoing')
            f.classList.remove('reveal')
        }
    }

    function hideFrameImmediately(f) {
        if (!f)
            return
        clearFrameVisual(f)
        if (f.classList)
            f.classList.remove('shown')
        if (f.setAttribute)
            f.setAttribute('aria-hidden', 'true')
    }

    function log(message) {
        if (state.bridge)
            state.bridge.log(String(message))
    }

    // Navigation runs one step at a time, so a burst of key presses never
    // loads two chapters over each other.
    function run(step) {
        ++state.navBusy
        state.queue = state.queue
            .then(step)
            .catch(error => {
                if (error && error.cancelled)
                    return
                log(error && error.stack || error)
            })
            .finally(() => {
                state.navBusy = Math.max(0, state.navBusy - 1)
            })
        return state.queue
    }

    // --- Geometry --------------------------------------------------------

    function isNudgeGuarded() {
        return performance.now() < state.nudgeGuardUntil
    }

    function isNudgeDelta(w, h) {
        if (state.stageWidth <= 0 || state.stageHeight <= 0)
            return false
        return w === state.stageWidth
            && h < state.stageHeight
            && state.stageHeight - h <= 2
    }

    function effectiveStageSize() {
        const s = stage()
        const w = s ? s.clientWidth : 0
        const h = s ? s.clientHeight : 0
        if (isNudgeGuarded() && isNudgeDelta(w, h))
            return { width: state.stageWidth, height: state.stageHeight }
        return { width: w, height: h }
    }

    // The frame holds exactly one screen: one column (or two side by side)
    // with half a gap on each side, so moving by the frame's width shows the
    // next screen with the same margins. A wide window keeps lines at a
    // comfortable measure and centers the frame.
    function computeGeometry(verticalOverride) {
        const s = state.style
        const vertical = verticalOverride !== undefined ? verticalOverride : state.vertical
        const size = effectiveStageSize()
        const W = Math.max(160, size.width), H = Math.max(160, size.height)
        const em = 16 * s.fontScale
        const measure = s.measure * em
        const side = Math.max(20, Math.min(Math.round(W * s.margin), Math.floor((W - 120) / 2)))
        if (vertical) {
            const availH = Math.max(160, H - s.marginTop - s.marginBottom)
            const height = Math.max(160, Math.min(Math.round(measure * 1.2), availH))
            const width = Math.max(160, W - 2 * side)
            return { scroll: s.layout === 'scroll', vertical: true, width, height,
                     top: Math.max(s.marginTop, Math.round((H - height) / 2)),
                     left: Math.round((W - width) / 2), columns: 1, gap: 2 * side, column: width, step: width }
        }
        if (s.layout === 'scroll') {
            const column = Math.max(120, Math.floor(Math.min(measure, W - 2 * side)))
            const width = column + 2 * side
            return { scroll: true, vertical: false, width, height: H, top: 0, left: Math.round((W - width) / 2), columns: 1,
                     gap: 2 * side, column, step: Math.max(100, H - s.marginTop - s.marginBottom - 2 * em) }
        }
        const height = Math.max(160, H - s.marginTop - s.marginBottom)
        const singleForced = !!s.singleColumn
        const twoGap = clamp(Math.round(W * 0.0875), 56, 112) & ~1
        const twoFit = !singleForced && (W - 2 * side - twoGap) / 2 >= 21 * em
        // Fall back to one column when tiled too narrow or while Companion is docked.
        const wantDouble = !singleForced && (s.layout === 'double' || (s.layout === 'auto' && twoFit && W > H * 1.15))
        const columns = wantDouble && W >= 360 ? 2 : 1
        let gap = columns === 2 ? twoGap : 2 * side
        if (columns === 2 && W - 2 * gap < 240)
            gap = Math.max(24, Math.floor((W - 240) / 2) & ~1)
        const maxCol = columns === 2
            ? Math.min(measure, (W - 2 * side - gap) / 2, (W - 2 * gap) / 2)
            : Math.min(measure, W - 2 * side)
        const column = Math.max(120, Math.floor(maxCol))
        const width = Math.max(120, columns * (column + gap))
        return { scroll: false, vertical: false, width, height, top: s.marginTop, left: Math.round((W - width) / 2),
                 columns, gap, column, step: width }
    }

    function layoutCss(g, rtlOverride) {
        const s = state.style
        const rtl = rtlOverride !== undefined ? rtlOverride : state.rtl
        if (g.vertical)
            return `html { height: ${g.height}px !important; width: ${g.width}px !important;
                           box-sizing: border-box !important; margin: 0 !important; padding: 0 !important;
                           columns: auto !important;
                           overflow-x: ${g.scroll ? 'auto' : 'hidden'} !important;
                           overflow-y: hidden !important; }
                    html::-webkit-scrollbar { display: none; }
                    img, svg, video, object, embed { max-height: ${g.height - 6}px !important; max-width: ${g.width - 6}px !important; }`
        const dirRule = rtl ? 'direction: rtl;' : ''
        if (g.scroll)
            return `html { ${dirRule} height: auto !important; columns: auto !important; overflow-x: hidden !important;
                           overflow-y: auto !important; box-sizing: border-box !important; margin: 0 !important;
                           padding: ${s.marginTop}px ${g.gap / 2}px ${s.marginBottom}px !important; }
                    html::-webkit-scrollbar { display: none; }
                    img, svg, video { max-height: ${Math.round(g.height * 0.9)}px !important; }`
        return `html { ${dirRule} height: ${g.height}px !important; width: ${g.width}px !important;
                       box-sizing: border-box !important; margin: 0 !important; padding: 0 ${g.gap / 2}px !important;
                       column-count: ${g.columns} !important; column-width: auto !important;
                       column-gap: ${g.gap}px !important; column-fill: auto !important; overflow: hidden !important; }
                body * { column-span: none !important; }
                p, li, dd, dt, blockquote, div, section, article, aside, header, footer, main, nav, figure, figcaption,
                h1, h2, h3, h4, h5, h6 {
                    max-width: 100% !important; min-width: 0; box-sizing: border-box;
                    overflow-x: clip; overflow-clip-margin: 4px;
                }
                img, svg, video, object, embed { max-height: ${g.height - 6}px !important; }`
    }

    // --- Styles ----------------------------------------------------------

    function typographyCss(hyphenOverride) {
        const s = state.style, t = s.theme
        const hyphenation = hyphenOverride !== undefined ? hyphenOverride : state.hyphenation
        const own = !s.publisher
        const safeFont = sanitizeFontFamily(s.font)
        const family = own && safeFont ? `"${safeFont}", "Literata", serif` : ''
        const weight = clamp(Math.round(s.fontWeight || 400), 300, 700)
        const boldWeight = Math.min(900, weight + 250)
        const headingWeight = clamp(weight + 100, 500, 700)
        const accentInk = t.accentInk || t.link
        const searchUnderline = t.searchUnderline || t.link
        const paragraphSpacing = clamp(s.paragraphSpacing !== undefined ? Number(s.paragraphSpacing) : 0.0, 0, 1.2)
        const literaryIndent = own && paragraphSpacing <= 0.15
            ? `p[data-cb-flow] + p[data-cb-flow] { text-indent: 1.4em; }
h1 + p[data-cb-flow], h2 + p[data-cb-flow], h3 + p[data-cb-flow], h4 + p[data-cb-flow],
hr + p[data-cb-flow], blockquote + p[data-cb-flow], [data-cb-dropcap] { text-indent: 0 !important; }`
            : ''
        const colorRules = own
            ? `html, html body:not(#__cb_none) { color: ${t.fg} !important; }
               html body:not(#__cb_none) *, html body:not(#__cb_none) *::before, html body:not(#__cb_none) *::after {
                   color: inherit !important; background-color: transparent !important;
               }
               html body:not(#__cb_none) pre { background-color: ${t.dark ? 'rgba(255,255,255,0.05)' : 'rgba(0,0,0,0.04)'} !important;
                     padding: 0.7em 0.9em; border-radius: 6px; }
               html body:not(#__cb_none) :not(pre) > code { background-color: ${t.dark ? 'rgba(255,255,255,0.07)' : 'rgba(0,0,0,0.05)'} !important;
                                  padding: 0.08em 0.28em; border-radius: 3px; }`
            : t.dark
                ? `html, html body:not(#__cb_none) { color: ${t.fg} !important; }
                   html body:not(#__cb_none) *, html body:not(#__cb_none) *::before, html body:not(#__cb_none) *::after {
                       color: inherit !important; background-color: transparent !important;
                   }
                   html body:not(#__cb_none) pre, html body:not(#__cb_none) code, html body:not(#__cb_none) blockquote,
                   html body:not(#__cb_none) aside, html body:not(#__cb_none) th, html body:not(#__cb_none) [class*="callout"],
                   html body:not(#__cb_none) [class*="note"], html body:not(#__cb_none) [class*="box"],
                   html body:not(#__cb_none) [class*="tip"], html body:not(#__cb_none) [class*="sidebar"] {
                       background-color: rgba(255, 255, 255, 0.06) !important;
                   }`
                : `body, body *, body *::before, body *::after { color: inherit; }`
        const darkMediaRules = t.dark ? `
svg:not(:has(image)) { filter: invert(0.86) hue-rotate(180deg); }
img[src$=".svg" i], img[src*=".svg?" i], img[src^="data:image/svg+xml" i], img[data-cb-lineart] {
    filter: invert(0.86) hue-rotate(180deg) !important;
}
img[data-cb-matte] {
    background-color: rgba(242, 239, 232, 0.86) !important;
    border-radius: 4px;
    padding: 3px;
    filter: brightness(0.92) contrast(1.02) !important;
}
img:not([data-cb-lineart]):not([data-cb-matte]):not([src$=".svg" i]):not([src*=".svg?" i]):not([src^="data:image/svg+xml" i]) {
    filter: brightness(0.88) contrast(1.04);
}` : ''
        // Keep author color/font attributes legible even when an EPUB ships
        // legacy <font color="black"> or low-contrast inline CSS under dark themes.
        const legacyColorReset = (own || t.dark)
            ? `font[color] { color: inherit !important; }
               body [style] { -webkit-text-fill-color: inherit !important; }`
            : ''
        return `
@font-face { font-family: "Literata"; src: url("clothbound://local/app/fonts/Literata.ttf"); font-weight: 200 900; font-style: normal; font-display: block; }
@font-face { font-family: "Literata"; src: url("clothbound://local/app/fonts/Literata-Italic.ttf"); font-weight: 200 900; font-style: italic; font-display: block; }
html { background: ${t.bg} !important; color: ${t.fg} !important; font-size: ${s.fontScale * 100}% !important;
       -webkit-text-size-adjust: none; text-rendering: optimizeLegibility; font-kerning: normal;
       font-variant-ligatures: common-ligatures; font-optical-sizing: auto; }
body { margin: 0 !important; padding: 0 !important; width: auto !important; max-width: none !important;
       min-height: 0 !important; height: auto !important; background: transparent !important;
       overflow-wrap: break-word; }
body, body :not(table):not(thead):not(tbody):not(tfoot):not(tr):not(td):not(th) {
    text-wrap-mode: wrap !important;
}
nobr { white-space: normal !important; }
${colorRules}
${legacyColorReset}
html body:not(#__cb_none) a, html body:not(#__cb_none) a * { color: ${t.link} !important; }
a { text-decoration: none !important; }
::selection { background: ${t.selection}; }
::highlight(cb-spoken) { color: ${t.muted}; }
::highlight(cb-search) { background-color: transparent; text-decoration: underline solid ${searchUnderline}; text-decoration-thickness: 2px; text-underline-offset: 3px; }
::highlight(cb-found) { background-color: ${t.selection}; text-decoration: underline solid ${searchUnderline}; text-decoration-thickness: 2.5px; text-underline-offset: 3px; }
::highlight(cb-mark-yellow) { background-color: ${t.markYellow}; color: ${t.fg}; }
::highlight(cb-mark-green) { background-color: ${t.markGreen}; color: ${t.fg}; }
::highlight(cb-mark-blue) { background-color: ${t.markBlue}; color: ${t.fg}; }
::highlight(cb-mark-pink) { background-color: ${t.markPink}; color: ${t.fg}; }
::highlight(cb-noted) { text-decoration: underline dotted ${accentInk}; text-decoration-thickness: 2px; text-underline-offset: 3px; }
::highlight(cb-speaking) { background-color: ${t.speaking}; color: ${t.fg}; }
img, svg, video { max-width: 100% !important; object-fit: contain; break-inside: avoid; }
img, svg { cursor: zoom-in; }
a img, a svg { cursor: pointer; }
img { height: auto; }
html body:not(#__cb_none) math, html body:not(#__cb_none) math * { color: ${t.fg} !important; fill: currentColor; stroke: currentColor; }
${darkMediaRules}
h1, h2, h3, h4, h5, h6 { break-after: avoid; break-inside: avoid; }
p { widows: 2; orphans: 2; }
figure { break-inside: avoid; }
figure[data-cb-tall] { break-inside: auto !important; }
pre, table { break-inside: auto; max-width: 100%; }
pre[data-cb-short], table[data-cb-short] { break-inside: avoid; }
table[data-cb-wide] { display: block !important; max-width: 100% !important; overflow-x: auto !important; }
pre, code, kbd, samp, tt { font-family: ui-monospace, "JetBrainsMono Nerd Font", monospace !important; }
pre { white-space: pre-wrap !important; overflow-wrap: anywhere; }
${family ? `body, body :not(pre):not(code):not(kbd):not(samp):not(tt) { font-family: ${family} !important; }` : ''}
${own ? `body, p, li, dd, dt, blockquote, td { font-weight: ${weight} !important; }
b, strong, th { font-weight: ${boldWeight} !important; }
h1, h2, h3, h4, h5, h6 { font-weight: ${headingWeight} !important; }
h1, h2 { line-height: 1.2 !important; letter-spacing: -0.01em; }
p, li, dd, dt, blockquote, div, td { line-height: ${s.lineHeight} !important; }
p { margin-top: 0 !important; margin-bottom: ${paragraphSpacing}em !important; }
${literaryIndent}
html body:not(#__cb_none) [data-cb-dropcap]::first-letter { initial-letter: 3; font-weight: ${headingWeight}; color: ${accentInk} !important; margin-inline-end: 0.14em; }
[data-cb-flow] { text-align: ${s.justify ? 'justify' : 'start'} !important;
                 ${s.justify && hyphenation ? 'hyphens: manual; -webkit-hyphens: manual;' : 'hyphens: none;'} }` : ''}
`
    }

    function styleElement(doc, id) {
        let map = docStyles.get(doc)
        if (map && map[id] && map[id].localName === 'style')
            return map[id]
        const existing = doc.getElementById(id)
        let element = existing && existing.localName === 'style' ? existing : null
        if (!element) {
            element = doc.createElementNS('http://www.w3.org/1999/xhtml', 'style')
            if (!existing)
                element.id = id
            const head = doc.head || doc.querySelector('head') || doc.documentElement
            head.appendChild(element)
        }
        if (!map) {
            map = Object.create(null)
            docStyles.set(doc, map)
        }
        map[id] = element
        return element
    }

    // Inline style="color: #000 !important" beats stylesheet !important rules in
    // CSS cascade; clear forced author ink/fill/bg inline declarations when our
    // theme is active (especially dark themes) so text never turns invisible,
    // while preserving the original inline values so switching Dark -> Publisher
    // Light restores publisher styling losslessly.
    function normalizeInlineContrast(doc) {
        if (!doc || !doc.body || !state.style || typeof doc.querySelectorAll !== 'function')
            return
        const s = state.style
        const enforce = !s.publisher || !!(s.theme && s.theme.dark)
        const props = ['color', '-webkit-text-fill-color', 'background-color', 'background', 'opacity']
        if (!enforce) {
            const savedMap = docSavedInline.get(doc)
            if (!savedMap)
                return
            for (const [el, saved] of savedMap.entries()) {
                const st = el && el.style
                if (!st || typeof st.setProperty !== 'function' || typeof st.removeProperty !== 'function')
                    continue
                for (const prop of props) {
                    const orig = saved[prop]
                    if (orig && orig[0])
                        st.setProperty(prop, orig[0], orig[1] || '')
                    else
                        st.removeProperty(prop)
                }
            }
            docSavedInline.delete(doc)
            return
        }
        let savedMap = docSavedInline.get(doc)
        if (!savedMap) {
            savedMap = new Map()
            docSavedInline.set(doc, savedMap)
        }
        const cleanInline = (el) => {
            const st = el && el.style
            if (!st || typeof st.removeProperty !== 'function')
                return
            const hasGet = typeof st.getPropertyValue === 'function' && typeof st.getPropertyPriority === 'function'
            const hasColor = !!st.color
            const hasFill = !!st.webkitTextFillColor
            const hasBgColor = !!st.backgroundColor
            const hasBg = !!(st.background && !String(st.background).includes('url('))
            const opVal = (st.opacity !== '' && st.opacity !== undefined) ? parseFloat(st.opacity) : NaN
            const needOpacityFix = Number.isFinite(opVal) && opVal > 0 && opVal < 0.55
            if (!hasColor && !hasFill && !hasBgColor && !hasBg && !needOpacityFix)
                return
            if (!savedMap.has(el)) {
                const snap = {}
                if (hasGet) {
                    for (const prop of props)
                        snap[prop] = [st.getPropertyValue(prop), st.getPropertyPriority(prop)]
                } else {
                    snap.color = [st.color || '', '']
                    snap['-webkit-text-fill-color'] = [st.webkitTextFillColor || '', '']
                    snap['background-color'] = [st.backgroundColor || '', '']
                    snap.background = [st.background || '', '']
                    snap.opacity = [st.opacity !== undefined ? String(st.opacity) : '', '']
                }
                savedMap.set(el, snap)
            }
            if (hasColor)
                st.removeProperty('color')
            if (hasFill)
                st.removeProperty('-webkit-text-fill-color')
            if (hasBgColor)
                st.removeProperty('background-color')
            if (hasBg)
                st.removeProperty('background')
            if (needOpacityFix && typeof st.setProperty === 'function')
                st.setProperty('opacity', '0.85', 'important')
        }
        cleanInline(doc.documentElement)
        cleanInline(doc.body)
        const styled = doc.querySelectorAll('body [style]')
        if (!styled || typeof styled[Symbol.iterator] !== 'function')
            return
        for (const el of styled)
            cleanInline(el)
    }

    function applyTypography(doc, hyphenOverride) {
        const el = styleElement(doc, 'cb-typography')
        const css = typographyCss(hyphenOverride)
        if (el.textContent !== css)
            el.textContent = css
        normalizeInlineContrast(doc)
    }

    function applyLayoutTo(targetFrame, doc, g, rtlOverride) {
        const vp = viewport()
        if (vp) {
            if (targetFrame === frame()) {
                vp.style.left = g.left + 'px'
                vp.style.top = g.top + 'px'
                vp.style.width = g.width + 'px'
                vp.style.height = g.height + 'px'
                const feather = Math.min(44, Math.max(16, Math.floor(g.gap / 2 - 4)))
                vp.style.setProperty('--cb-feather', feather + 'px')
            }
            targetFrame.style.left = '0px'
            targetFrame.style.top = '0px'
        } else {
            targetFrame.style.left = g.left + 'px'
            targetFrame.style.top = g.top + 'px'
        }
        targetFrame.style.width = g.width + 'px'
        targetFrame.style.height = g.height + 'px'
        const layoutEl = styleElement(doc, 'cb-layout')
        const css = layoutCss(g, rtlOverride)
        if (layoutEl.textContent !== css)
            layoutEl.textContent = css
        // Cover pages often size their SVG at 100% of a height that columns
        // don't have; give them the page's.
        for (const svg of doc.querySelectorAll('svg')) {
            const height = svg.getAttribute('height')
            if (height && height.trim().endsWith('%')) {
                svg.style.setProperty('height', g.height - 6 + 'px', 'important')
                svg.style.setProperty('width', '100%', 'important')
            }
        }
    }

    function applyLayout() {
        const doc = chapterDocument()
        const size = effectiveStageSize()
        state.stageWidth = size.width
        state.stageHeight = size.height
        const g = state.geometry = computeGeometry()
        applyLayoutTo(frame(), doc, g, state.rtl)
    }

    // Prevent tall <pre>/<table>/<figure> blocks from clipping off multi-column
    // pages, let overly wide tables scroll horizontally, and force any author
    // nowrap/pre inline or block styles to wrap inside the column. Batches all
    // layout reads before DOM writes to avoid reflow thrashing.
    function fitBlocks(doc, g) {
        if (!doc || !g)
            return
        const view = doc.defaultView
        const rootEl = doc.documentElement
        const nowrapChecked = !!(rootEl && rootEl.hasAttribute && rootEl.hasAttribute('data-cb-nowrap-checked'))
        if (view && !g.scroll && !g.vertical && !nowrapChecked) {
            if (rootEl && rootEl.setAttribute)
                rootEl.setAttribute('data-cb-nowrap-checked', '1')
            const skipNowrap = new Set([
                'table', 'thead', 'tbody', 'tfoot', 'tr', 'td', 'th',
                'pre', 'code', 'kbd', 'samp', 'tt', 'math', 'svg', 'script', 'style',
            ])
            const nowrapFixes = []
            for (const el of doc.querySelectorAll('body *')) {
                const tag = el.localName
                if (skipNowrap.has(tag))
                    continue
                if (el.namespaceURI && el.namespaceURI !== 'http://www.w3.org/1999/xhtml')
                    continue
                if (el.closest && el.closest('pre, code, kbd, samp, tt, math, svg, table'))
                    continue
                const ws = view.getComputedStyle(el).whiteSpace
                if (ws === 'nowrap')
                    nowrapFixes.push([el, 'normal'])
                else if (ws === 'pre')
                    nowrapFixes.push([el, 'pre-wrap'])
            }
            for (const [el, mode] of nowrapFixes)
                el.style.setProperty('white-space', mode, 'important')
        }
        const blocks = [...doc.querySelectorAll('pre, table, figure')]
        if (!blocks.length)
            return
        const measurements = blocks.map(el => {
            const rect = el.getBoundingClientRect()
            return { el, tag: el.localName, height: Math.max(rect.height, el.scrollHeight || 0),
                     width: Math.max(rect.width, el.scrollWidth || 0) }
        })
        const tallThreshold = g.height * 0.78
        const shortThreshold = g.height * 0.6
        for (const m of measurements) {
            if (m.tag === 'figure') {
                if (m.height > tallThreshold)
                    m.el.setAttribute('data-cb-tall', '')
                else
                    m.el.removeAttribute('data-cb-tall')
            } else {
                if (!g.scroll && m.height > 0 && m.height <= shortThreshold)
                    m.el.setAttribute('data-cb-short', '')
                else
                    m.el.removeAttribute('data-cb-short')
            }
            if (m.tag === 'table') {
                if (m.width > g.column + 2)
                    m.el.setAttribute('data-cb-wide', '')
                else
                    m.el.removeAttribute('data-cb-wide')
            }
        }
    }

    // Inspect decoded raster images once so transparent monochrome line-art /
    // math equations invert cleanly in dark mode instead of disappearing.
    // Skipped in light themes where data-cb-lineart/data-cb-matte rules are inactive.
    let probeCanvas = null
    function classifyImages(doc) {
        if (!doc || !doc.images || !doc.images.length)
            return
        if (!state.style || !state.style.theme || !state.style.theme.dark)
            return
        try {
            if (!probeCanvas) {
                probeCanvas = document.createElement('canvas')
                probeCanvas.width = 32
                probeCanvas.height = 32
            }
            const ctx = probeCanvas.getContext('2d', { willReadFrequently: true })
            if (!ctx)
                return
            for (const img of doc.images) {
                if (img.hasAttribute('data-cb-img-checked') || !img.complete || img.naturalWidth <= 0 || img.naturalHeight <= 0)
                    continue
                const src = img.currentSrc || img.src || ''
                if (/\.svg(?:$|\?)|^data:image\/svg\+xml/i.test(src)) {
                    img.setAttribute('data-cb-img-checked', '1')
                    continue
                }
                img.setAttribute('data-cb-img-checked', '1')
                const w = Math.min(32, img.naturalWidth), h = Math.min(32, img.naturalHeight)
                ctx.clearRect(0, 0, w, h)
                ctx.drawImage(img, 0, 0, w, h)
                const data = ctx.getImageData(0, 0, w, h).data
                const total = w * h
                let transparent = 0, opaque = 0, darkLowChroma = 0, whitePaper = 0, colorful = 0
                for (let i = 0; i < data.length; i += 4) {
                    const a = data[i + 3]
                    if (a < 200) {
                        ++transparent
                    } else {
                        ++opaque
                        const r = data[i], g = data[i + 1], b = data[i + 2]
                        const luma = (r * 299 + g * 587 + b * 114) / 1000
                        const chroma = Math.max(r, g, b) - Math.min(r, g, b)
                        if (luma < 95 && chroma < 45)
                            ++darkLowChroma
                        else if (luma > 225 && chroma < 28)
                            ++whitePaper
                        else if (chroma >= 45)
                            ++colorful
                    }
                }
                if (transparent / total > 0.08 && opaque > 0) {
                    const darkShare = darkLowChroma / opaque
                    if (darkShare > 0.72)
                        img.setAttribute('data-cb-lineart', '')
                    else if (darkShare > 0.15)
                        img.setAttribute('data-cb-matte', '')
                } else if (opaque > 0 && whitePaper / opaque > 0.72 && darkLowChroma / opaque > 0.015 && colorful / opaque < 0.05) {
                    // Opaque black-on-white diagrams/equations/text plates invert cleanly in dark mode.
                    img.setAttribute('data-cb-lineart', '')
                }
            }
        } catch (e) { }
    }

    // --- Preparing a chapter -----------------------------------------------

    function detectDirectionOf(doc) {
        const view = doc.defaultView
        const htmlStyle = view.getComputedStyle(doc.documentElement)
        const bodyStyle = doc.body ? view.getComputedStyle(doc.body) : htmlStyle
        const wm = bodyStyle.writingMode && bodyStyle.writingMode !== 'horizontal-tb'
            ? bodyStyle.writingMode : (htmlStyle.writingMode || 'horizontal-tb')
        const vertical = wm === 'vertical-rl' || wm === 'vertical-lr' ? wm : ''
        let rtl
        if (vertical) {
            rtl = vertical === 'vertical-rl'
        } else {
            const bookRtl = !!(state.book && state.book.rtl)
            const docRtl = htmlStyle.direction === 'rtl' || bodyStyle.direction === 'rtl'
            rtl = bookRtl || docRtl
        }
        return { rtl, vertical }
    }

    // Running text is marked so the reader's alignment applies to it and
    // not to centered headings, verse, or end-aligned signatures.
    // Batch all getComputedStyle reads before setAttribute writes to avoid O(N²) reflows.
    const BLOCK_TAGS = new Set([
        'address', 'article', 'aside', 'blockquote', 'dd', 'details', 'dialog', 'div', 'dl', 'dt',
        'fieldset', 'figcaption', 'figure', 'footer', 'form', 'h1', 'h2', 'h3', 'h4', 'h5', 'h6',
        'header', 'hgroup', 'hr', 'li', 'main', 'nav', 'ol', 'p', 'pre', 'section', 'table', 'ul',
    ])
    function hasOwnInlineText(element) {
        const stack = element && element.childNodes ? [...element.childNodes] : []
        while (stack.length) {
            const child = stack.pop()
            if (!child)
                continue
            if (child.nodeType === Node.TEXT_NODE) {
                if (child.data && child.data.trim())
                    return true
            } else if (child.nodeType === 1) {
                const tag = child.localName || (child.tagName ? child.tagName.toLowerCase() : '')
                if (!BLOCK_TAGS.has(tag) && tag !== 'script' && tag !== 'style' && tag !== 'svg' && tag !== 'math') {
                    const kids = child.childNodes
                    if (kids) {
                        for (let i = kids.length - 1; i >= 0; --i)
                            stack.push(kids[i])
                    }
                }
            }
        }
        return false
    }

    function markFlow(doc, rtlOverride) {
        const rtl = rtlOverride !== undefined ? rtlOverride : state.rtl
        const view = doc.defaultView
        const startEdge = rtl ? 'right' : 'left'
        const candidates = []
        for (const element of doc.querySelectorAll('p, li, dd, blockquote, div')) {
            if (hasOwnInlineText(element))
                candidates.push(element)
        }
        const flow = []
        for (const element of candidates) {
            const align = view.getComputedStyle(element).textAlign
            if (align === 'start' || align === startEdge || align === 'justify' || align === '-webkit-auto')
                flow.push(element)
        }
        for (const element of flow)
            element.setAttribute('data-cb-flow', '')
    }

    function hyphenate(doc, mapOverride) {
        const targetMap = mapOverride || state.hyphenatedNodes
        const walker = doc.createTreeWalker(doc.body || doc.documentElement, NodeFilter.SHOW_TEXT)
        for (let node = walker.nextNode(); node; node = walker.nextNode()) {
            const parent = node.parentElement
            if (parent && parent.closest('[data-cb-flow]') && !parent.closest('a, code, pre, kbd, samp, tt')) {
                const before = node.data
                Hyphenation.node(node)
                if (node.data !== before && !targetMap.has(node))
                    targetMap.set(node, before)
            }
        }
    }

    function unhyphenate() {
        for (const [node, original] of state.hyphenatedNodes)
            node.data = original
        state.hyphenatedNodes.clear()
    }

    async function settle(doc) {
        try { await doc.fonts.ready } catch (e) { }
        const images = [...doc.images].filter(image => !image.complete)
        if (images.length)
            await Promise.race([
                Promise.all(images.map(image => image.decode().catch(() => { }))),
                new Promise(resolve => setTimeout(resolve, 1500)),
            ])
    }

    function hasPublisherDropCap(p, view) {
        const dropClassRe = /(?:^|[\s_-])(drop[-_]?cap|initial|lettrine|first[-_]?letter|cap[-_]?drop|ornament)/i
        const pClass = (p.getAttribute && p.getAttribute('class')) || ''
        if (dropClassRe.test(pClass))
            return true
        let firstSignificant = null
        if (p.childNodes) {
            for (const child of p.childNodes) {
                if (child.nodeType === Node.TEXT_NODE) {
                    if (child.data && child.data.trim()) {
                        firstSignificant = child
                        break
                    }
                } else if (child.nodeType === 1) {
                    firstSignificant = child
                    break
                }
            }
        }
        const pCs = view && typeof view.getComputedStyle === 'function' ? view.getComputedStyle(p) : null
        const pFontSize = pCs ? parseFloat(pCs.fontSize) : NaN
        if (firstSignificant && firstSignificant.nodeType === 1) {
            const tag = firstSignificant.localName || ''
            if (tag === 'img' || tag === 'svg')
                return true
            const cls = (firstSignificant.getAttribute && firstSignificant.getAttribute('class')) || ''
            const shortLen = (firstSignificant.textContent || '').trim().length
            if (shortLen > 0 && shortLen <= 3 && dropClassRe.test(cls))
                return true
            if (view && typeof view.getComputedStyle === 'function') {
                const cs = view.getComputedStyle(firstSignificant)
                if (cs) {
                    if (cs.float === 'left' || cs.float === 'right')
                        return true
                    if (cs.initialLetter && cs.initialLetter !== 'normal')
                        return true
                    const fs = parseFloat(cs.fontSize)
                    if (shortLen > 0 && shortLen <= 3 && Number.isFinite(fs) && Number.isFinite(pFontSize) && fs > pFontSize * 1.45)
                        return true
                }
            }
        }
        if (view && typeof view.getComputedStyle === 'function') {
            try {
                const fl = view.getComputedStyle(p, '::first-letter')
                if (fl) {
                    if (fl.float === 'left' || fl.float === 'right')
                        return true
                    if (fl.initialLetter && fl.initialLetter !== 'normal')
                        return true
                    const fs = parseFloat(fl.fontSize)
                    if (Number.isFinite(fs) && Number.isFinite(pFontSize) && fs > pFontSize * 1.45)
                        return true
                }
            } catch (e) { }
        }
        return false
    }

    // A chapter opens with a drop cap, in Clothbound's own typography, for
    // horizontal left-to-right text (DropCap, dropcap.js, picks the paragraph).
    function markDropCap(doc, rtlOverride, verticalOverride) {
        const rtl = rtlOverride !== undefined ? rtlOverride : state.rtl
        const vertical = verticalOverride !== undefined ? verticalOverride : state.vertical
        for (const old of doc.querySelectorAll('[data-cb-dropcap]'))
            old.removeAttribute('data-cb-dropcap')
        const s = state.style
        if (s.publisher || s.dropCap === false || rtl || vertical || typeof DropCap === 'undefined')
            return
        const limit = DropCap.lookahead || 8
        const paragraphs = [...doc.querySelectorAll('p[data-cb-flow]')].slice(0, limit)
        const view = doc.defaultView
        for (const p of paragraphs) {
            if (hasPublisherDropCap(p, view))
                return
        }
        const index = DropCap.choose(paragraphs.map(p => ({
            text: p.textContent,
            excluded: !!p.closest('blockquote, aside, figure, table, nav, header, footer, li, [class*="epigraph" i]'),
        })))
        if (index >= 0)
            paragraphs[index].setAttribute('data-cb-dropcap', '')
    }

    function effectiveChapterLanguage(doc) {
        const bookLang = state.book && typeof state.book.language === 'string' ? state.book.language.trim() : ''
        if (bookLang)
            return bookLang
        const root = doc && doc.documentElement
        if (root && typeof root.getAttribute === 'function') {
            const docLang = (root.getAttribute('lang') || root.getAttribute('xml:lang') || '').trim()
            if (docLang)
                return docLang
        }
        return ''
    }

    async function prepareDocument(doc, isStale) {
        // Strip any <meta http-equiv="refresh"> inside untrusted book chapters.
        if (typeof doc.querySelectorAll === 'function') {
            for (const meta of [...doc.querySelectorAll('meta[http-equiv]')]) {
                const equiv = (meta.getAttribute && meta.getAttribute('http-equiv') || '').trim().toLowerCase()
                if (equiv === 'refresh' && typeof meta.remove === 'function')
                    meta.remove()
            }
        }
        const hyphenatedNodes = new Map()
        const { rtl, vertical } = detectDirectionOf(doc)
        markFlow(doc, rtl)
        markDropCap(doc, rtl, vertical)
        const s = state.style
        const hyphenation = !s.publisher && s.justify && s.hyphenate && await Hyphenation.load(effectiveChapterLanguage(doc))
        if (isStale && isStale()) {
            const err = new Error('Chapter preparation superseded')
            err.cancelled = true
            throw err
        }
        if (hyphenation)
            hyphenate(doc, hyphenatedNodes)
        applyTypography(doc, hyphenation)
        const onlyActive = fn => event => {
            if (doc === chapterDocument())
                fn(event)
        }
        doc.addEventListener('click', onlyActive(onChapterClick), true)
        doc.addEventListener('auxclick', event => {
            if (doc !== chapterDocument())
                return
            const anchor = event.target && event.target.closest ? event.target.closest('a[href], area[href], a') : null
            if (anchor && hrefOf(anchor)) {
                event.preventDefault()
                event.stopPropagation()
            }
        }, true)
        doc.addEventListener('wheel', onlyActive(onWheel), { passive: false })
        doc.addEventListener('scroll', onlyActive(scheduleMarginNotes), { passive: true })
        doc.addEventListener('keydown', onlyActive(onKey), true)
        doc.addEventListener('copy', event => {
            if (doc !== chapterDocument())
                return
            const selection = doc.getSelection()
            if (!selection || selection.isCollapsed || !event.clipboardData)
                return
            event.clipboardData.setData('text/plain', selection.toString().split(SHY).join(''))
            event.preventDefault()
        })
        doc.addEventListener('dragstart', event => event.preventDefault())
        doc.addEventListener('selectionchange', onlyActive(onSelection))
        doc.addEventListener('mousemove', onlyActive(onHover), { passive: true })
        doc.addEventListener('mouseleave', () => { if (doc === chapterDocument()) hideFromHere(400) })
        return { rtl, vertical, hyphenation, hyphenatedNodes }
    }

    // --- Listening from a paragraph -------------------------------------------

    // While the book is read aloud, a play button waits in the margin beside
    // the paragraph under the pointer: a click moves the voice there.
    let fromHere = null, fromHereBlock = null, fromHereTimer = 0
    function fromHereButton() {
        if (!fromHere) {
            fromHere = document.createElement('button')
            fromHere.className = 'from-here'
            fromHere.title = state.style.strings.listenFromHere || ''
            fromHere.innerHTML = '<svg viewBox="0 0 16 16" width="12" height="12"><path d="M5 3.5v9l7-4.5z" fill="currentColor"/></svg>'
            fromHere.addEventListener('mouseenter', () => clearTimeout(fromHereTimer))
            fromHere.addEventListener('mouseleave', () => hideFromHere(300))
            fromHere.addEventListener('click', event => {
                event.preventDefault()
                if (fromHereBlock && state.bridge) {
                    const start = blockStart(fromHereBlock)
                    if (start !== null && state.bridge.listenFromSession)
                        state.bridge.listenFromSession(sessionId(), state.chapter, start)
                }
                hideFromHere(0)
            })
            document.getElementById('overlay').appendChild(fromHere)
        }
        return fromHere
    }
    function hideFromHere(delay) {
        clearTimeout(fromHereTimer)
        fromHereTimer = setTimeout(() => {
            if (fromHere)
                fromHere.classList.remove('shown')
            fromHereBlock = null
        }, delay)
    }
    // Where a paragraph's words begin, as an offset.
    function blockStart(block) {
        const walker = block.ownerDocument.createTreeWalker(block, NodeFilter.SHOW_TEXT)
        for (let node = walker.nextNode(); node; node = walker.nextNode())
            if (node.data.trim()) {
                const at = offsetOf(node, node.data.search(/\S/))
                if (at !== null)
                    return at
            }
        return null
    }
    function onHover(event) {
        if (!state.style || !state.style.listening || !state.index)
            return
        const block = event.target.closest && event.target.closest('p, h1, h2, h3, h4, h5, h6, li, blockquote, dd, figcaption')
        if (!block || !block.textContent.trim()) {
            hideFromHere(400)
            return
        }
        clearTimeout(fromHereTimer)
        if (block === fromHereBlock)
            return
        fromHereBlock = block
        // Beside the paragraph's first line, in the margin or the gutter.
        const range = block.ownerDocument.createRange()
        range.selectNodeContents(block)
        const line = range.getClientRects()[0]
        if (!line)
            return
        const frameRect = frame().getBoundingClientRect()
        const button = fromHereButton()
        if (state.vertical) {
            button.style.left = clamp(frameRect.left + line.left + line.width / 2 - 13, 4, window.innerWidth - 30) + 'px'
            button.style.top = Math.max(4, frameRect.top + line.top - 32) + 'px'
        } else if (state.rtl) {
            button.style.left = Math.min(window.innerWidth - 30, frameRect.left + line.right + 8) + 'px'
            button.style.top = (frameRect.top + line.top + line.height / 2 - 13) + 'px'
        } else {
            button.style.left = Math.max(4, frameRect.left + line.left - 34) + 'px'
            button.style.top = (frameRect.top + line.top + line.height / 2 - 13) + 'px'
        }
        button.classList.add('shown')
    }

    // What's at a point of the page (in the window's terms): its chapter and
    // offset, and the words selected, if any, for the right-click menu.
    function placeAt(x, y) {
        if (!state.index)
            return null
        const frameRect = frame().getBoundingClientRect()
        const doc = chapterDocument()
        let node = null, index = 0
        const fx = x - frameRect.left, fy = y - frameRect.top
        if (doc.caretPositionFromPoint) {
            const position = doc.caretPositionFromPoint(fx, fy)
            if (position) {
                node = position.offsetNode
                index = position.offset
            }
        } else if (doc.caretRangeFromPoint) {
            const range = doc.caretRangeFromPoint(fx, fy)
            if (range) {
                node = range.startContainer
                index = range.startOffset
            }
        }
        const offset = node ? offsetOf(node, index) : null
        if (offset === null)
            return null
        // From the start of the sentence the click was in.
        const text = state.index.text
        let start = offset
        while (start > 0 && !(start >= 2 && /[.!?\u2026]\s/.test(text.slice(start - 2, start))) && text[start - 1] !== '\n')
            --start
        while (start < text.length && /\s/.test(text[start]))
            ++start
        const selection = doc.getSelection()
        return { chapter: state.chapter, offset: start, selected: selection ? selection.toString().split(SHY).join('') : '' }
    }

    // --- The text model ------------------------------------------------------

    function buildIndex(doc) {
        const root = doc.body || doc.documentElement
        const skip = new Set(['script', 'style', 'template'])
        if (!doc.body)
            skip.add('head')
        const walker = doc.createTreeWalker(root, NodeFilter.SHOW_TEXT | NodeFilter.SHOW_CDATA_SECTION, {
            acceptNode(node) {
                for (let element = node.parentElement; element && element !== root; element = element.parentElement)
                    if (skip.has(element.localName))
                        return NodeFilter.FILTER_REJECT
                return NodeFilter.FILTER_ACCEPT
            },
        })
        const nodes = [], parts = [], byNode = new Map()
        let length = 0
        for (let node = walker.nextNode(); node; node = walker.nextNode()) {
            const shy = node.data.includes(SHY)
            const text = shy ? node.data.split(SHY).join('') : node.data
            const entry = { node, start: length, length: text.length, shy }
            nodes.push(entry)
            byNode.set(node, entry)
            parts.push(text)
            length += text.length
        }
        return { nodes, length, text: parts.join(''), byNode }
    }

    function dataIndex(entry, modelIndex) {
        if (!entry.shy)
            return Math.min(modelIndex, entry.node.data.length)
        const data = entry.node.data
        let model = 0
        for (let i = 0; i < data.length; ++i) {
            if (model === modelIndex)
                return i
            if (data[i] !== SHY)
                ++model
        }
        return data.length
    }

    function offsetOf(node, index) {
        if (!state.index || !node)
            return null
        const entry = state.index.byNode.get(node)
        if (entry) {
            if (!entry.shy)
                return entry.start + Math.min(index, entry.length)
            let model = 0
            for (let i = 0; i < index && i < node.data.length; ++i)
                if (node.data[i] !== SHY)
                    ++model
            return entry.start + model
        }
        // Selections (e.g. triple-click, cross-paragraph drags) often land on
        // an Element boundary instead of a Text node: map that DOM boundary to
        // the exact text-model offset via binary search over indexed nodes.
        const nodes = state.index.nodes
        if (!nodes.length)
            return 0
        const doc = chapterDocument()
        if (!doc || !doc.contains(node))
            return null
        const boundary = doc.createRange()
        try {
            const childCount = node.childNodes ? node.childNodes.length : 0
            boundary.setStart(node, clamp(index || 0, 0, childCount))
            boundary.collapse(true)
        } catch (e) {
            return null
        }
        let low = 0, high = nodes.length
        while (low < high) {
            const mid = (low + high) >> 1
            if (boundary.comparePoint(nodes[mid].node, 0) < 0)
                low = mid + 1
            else
                high = mid
        }
        return low < nodes.length ? nodes[low].start : state.index.length
    }

    // The text node and index for an offset, preferring a node that has the
    // character over one that merely ends there.
    function locate(offset) {
        const nodes = state.index.nodes
        if (!nodes.length)
            return null
        offset = clamp(offset, 0, state.index.length)
        let low = 0, high = nodes.length - 1
        while (low < high) {
            const middle = (low + high + 1) >> 1
            if (nodes[middle].start <= offset)
                low = middle
            else
                high = middle - 1
        }
        let at = low
        while (at + 1 < nodes.length && offset >= nodes[at].start + nodes[at].length)
            ++at
        const entry = nodes[at]
        return { node: entry.node, index: dataIndex(entry, offset - entry.start) }
    }

    function rangeFor(start, end) {
        const from = locate(start), to = locate(Math.max(start, end))
        if (!from || !to)
            return null
        const range = chapterDocument().createRange()
        range.setStart(from.node, from.index)
        range.setEnd(to.node, to.index)
        return range
    }

    // A rectangle for the character at an offset: the first visible one at
    // or after it, so an offset in collapsed whitespace still has a place.
    function rectAt(offset) {
        const doc = chapterDocument()
        const range = doc.createRange()
        for (let probe = offset, tries = 0; probe < state.index.length && tries < 400; ++tries) {
            const at = locate(probe)
            if (!at)
                break
            const data = at.node.data
            const startIdx = alignSurrogateStart(data, at.index)
            const step = codePointWidth(data, startIdx)
            const end = Math.min(data.length, startIdx + step)
            range.setStart(at.node, startIdx)
            range.setEnd(at.node, end)
            const rects = range.getClientRects()
            if (rects.length && (rects[0].width > 0 || rects[0].height > 0))
                return rects[0]
            probe += step
        }
        const at = locate(offset)
        const element = at && at.node.parentElement
        return element ? element.getBoundingClientRect() : null
    }

    function scrollerOf(doc) {
        return doc.scrollingElement || doc.documentElement
    }

    function scroller() {
        return scrollerOf(chapterDocument())
    }

    // The page a document position falls on.
    function pageAtPosition(x, y) {
        const g = state.geometry
        if (g.scroll && !g.vertical)
            return clamp(Math.floor((y + 1) / g.step), 0, state.pages - 1)
        if (state.rtl)
            return clamp(Math.floor((g.width - x) / g.step), 0, state.pages - 1)
        return clamp(Math.floor((x + 1) / g.step), 0, state.pages - 1)
    }

    function pageOfRect(rect) {
        if (!rect)
            return 0
        const el = scroller()
        const x = state.rtl ? (rect.left + rect.right) / 2 + el.scrollLeft : rect.left + el.scrollLeft
        return pageAtPosition(x, rect.top + el.scrollTop)
    }

    function pageOfOffset(offset) { return pageOfRect(rectAt(offset)) }

    function elementFor(fragment) {
        if (!fragment)
            return null
        const doc = chapterDocument()
        return doc.getElementById(fragment) || doc.querySelector(`[name="${CSS.escape(fragment)}"]`)
    }

    function pageOfElement(element) {
        if (!element)
            return 0
        const rects = element.getClientRects()
        return pageOfRect(rects.length ? rects[0] : element.getBoundingClientRect())
    }

    // The first character shown on the current screen.
    function firstVisibleOffset() {
        const g = state.geometry
        const found = firstOffsetPast(rect => {
            if (g.scroll && !g.vertical)
                return rect.bottom > 1
            return state.rtl ? rect.left < g.width - 1 : rect.right > 1
        })
        return found === null ? 0 : found
    }

    // The first character of the next screen: where this one ends.
    function nextPageOffset() {
        const g = state.geometry
        const found = firstOffsetPast(rect => {
            if (g.scroll && !g.vertical)
                return rect.top > g.height - 1
            return state.rtl ? rect.right < 1 : rect.left > g.width - 1
        })
        return found === null ? state.index.length : found
    }

    // The first character, in the text's order, whose box is past a line on
    // the screen; null when none is.
    function firstOffsetPast(past) {
        const nodes = state.index.nodes
        if (!nodes.length)
            return null
        const range = chapterDocument().createRange()
        let any = false
        const nodeIsPast = entry => {
            range.selectNodeContents(entry.node)
            const rects = range.getClientRects()
            if (rects.length)
                return past(rects[rects.length - 1])
            return null
        }
        let low = 0, high = nodes.length - 1, found = nodes.length - 1
        while (low <= high) {
            let middle = (low + high) >> 1
            let verdict = nodeIsPast(nodes[middle])
            // Nodes with no boxes (collapsed whitespace) take a neighbor's.
            let probe = middle
            while (verdict === null && probe < high)
                verdict = nodeIsPast(nodes[++probe])
            if (verdict === null)
                verdict = false
            if (verdict) {
                any = true
                found = middle
                high = middle - 1
            } else {
                low = probe + 1
            }
        }
        for (let at = found; at < nodes.length && at < found + 200; ++at) {
            const entry = nodes[at], data = entry.node.data
            if (!data.trim())
                continue
            let lowChar = 0, highChar = data.length - 1, first = -1
            while (lowChar <= highChar) {
                let middle = (lowChar + highChar) >> 1
                if (middle > lowChar)
                    middle = Math.max(lowChar, alignSurrogateStart(data, middle))
                // Unbroken soft hyphens and collapsed whitespace have no boxes;
                // probe forward to the next visible character before deciding.
                let probe = middle, rect = null, lastStep = 1
                while (probe <= highChar) {
                    const startIdx = alignSurrogateStart(data, probe)
                    const step = codePointWidth(data, startIdx)
                    lastStep = step
                    range.setStart(entry.node, startIdx)
                    range.setEnd(entry.node, Math.min(data.length, startIdx + step))
                    const rects = range.getClientRects()
                    const candidate = rects.length ? rects[rects.length - 1] : null
                    if (candidate && (candidate.width > 0 || candidate.height > 0)) {
                        probe = startIdx
                        rect = candidate
                        break
                    }
                    probe = startIdx + step
                }
                if (rect && past(rect)) {
                    first = probe
                    highChar = middle - 1
                } else {
                    lowChar = Math.max(middle + codePointWidth(data, middle), probe + lastStep)
                }
            }
            if (first >= 0) {
                while (first < data.length && /\s/.test(data[first]))
                    ++first
                first = alignSurrogateStart(data, first)
                if (first < data.length)
                    return offsetOf(entry.node, first)
            }
        }
        return any ? offsetOf(nodes[found].node, 0) || 0 : null
    }

    // A saved offset, checked against the text it pointed at, so a place
    // survives small differences in how the text is counted.
    function resolveOffset(offset, snippet) {
        const text = state.index.text
        offset = clamp(offset || 0, 0, text.length)
        if (!snippet || text.startsWith(snippet, offset))
            return offset
        const reach = 4000
        const from = Math.max(0, offset - reach)
        const near = text.slice(from, offset + reach + snippet.length).indexOf(snippet)
        if (near >= 0)
            return from + near
        const anywhere = text.indexOf(snippet)
        return anywhere >= 0 ? anywhere : offset
    }

    // --- Pages ---------------------------------------------------------------

    function measureDoc(doc, g, rtl, chapter) {
        const el = scrollerOf(doc)
        let pages
        if (g.scroll && !g.vertical) {
            pages = Math.max(1, Math.ceil((el.scrollHeight - 2) / g.step))
        } else {
            const end = Math.max(el.scrollWidth, ...lastBoxesOf(doc, g, rtl))
            pages = Math.max(1, Math.ceil((end - 2) / g.step))
        }
        // Printed page numbers in this chapter, by where they fall.
        const labels = []
        const targets = (state.book.pageTargets || []).filter(target => target.chapter === chapter)
        for (const target of targets) {
            const element = target.fragment
                ? (doc.getElementById(target.fragment) || doc.querySelector(`[name="${CSS.escape(target.fragment)}"]`))
                : null
            if (!element)
                continue
            const rect = element.getBoundingClientRect()
            const at = (g.scroll && !g.vertical)
                ? rect.top + el.scrollTop
                : rtl
                    ? g.width - ((rect.left + rect.right) / 2 + el.scrollLeft)
                    : rect.left + el.scrollLeft
            labels.push({ label: target.label, at })
        }
        labels.sort((a, b) => a.at - b.at)
        return { pages, labels }
    }

    function measure() {
        const measured = measureDoc(chapterDocument(), state.geometry, state.rtl, state.chapter)
        state.pages = measured.pages
        state.labels = measured.labels
    }

    // Where the last content box ends, for books whose final column is not
    // counted in the scroll width.
    function lastBoxesOf(doc, g, rtl) {
        const el = scrollerOf(doc)
        const body = doc.body || doc.documentElement
        const last = body.lastElementChild
        if (!last)
            return [0]
        const rects = last.getClientRects()
        const rect = rects.length ? rects[rects.length - 1] : last.getBoundingClientRect()
        return [rtl ? g.width - (rect.left + el.scrollLeft) : rect.right + el.scrollLeft]
    }

    function labelForPage(page) {
        const g = state.geometry
        const start = page * g.step + 2
        let label = ''
        for (const entry of state.labels)
            if (entry.at <= start)
                label = entry.label
        if (label)
            return label
        // Before this chapter's first marker, the page that began earlier.
        const earlier = (state.book.pageTargets || []).filter(target => target.chapter < state.chapter)
        return earlier.length ? earlier[earlier.length - 1].label : ''
    }

    // A turn under way lands at once (or hands off its live scroll offset for
    // smooth retargeting on rapid key repeats so turns never queue up).
    function cancelAnimation(keepCurrentScroll = false) {
        clearSwipe()
        const chapterAnim = state.chapterAnim
        if (chapterAnim) {
            state.chapterAnim = null
            if (chapterAnim.raf && typeof cancelAnimationFrame === 'function')
                cancelAnimationFrame(chapterAnim.raf)
            setTurningMask(false)
            hideFrameImmediately(chapterAnim.oldFrame)
            clearFrameVisual(chapterAnim.newFrame)
            if (chapterAnim.newFrame && chapterAnim.newFrame.classList)
                chapterAnim.newFrame.classList.add('shown')
            chapterAnim.finish()
            if (marginNotesDirty)
                scheduleMarginNotes()
        }
        const animation = state.animation
        if (!animation)
            return
        state.animation = null
        if (animation.raf && typeof cancelAnimationFrame === 'function')
            cancelAnimationFrame(animation.raf)
        setTurningMask(false)
        if (!keepCurrentScroll && state.geometry) {
            const horizontal = !state.geometry.scroll || state.geometry.vertical
            scroller().scrollTo({ [horizontal ? 'left' : 'top']: animation.target, behavior: 'instant' })
        }
        animation.finish(!keepCurrentScroll)
        if (!keepCurrentScroll && marginNotesDirty)
            scheduleMarginNotes()
    }

    function turnTo(page, animate) {
        const retargeting = !!state.animation
        cancelAnimation(animate)
        closeNote()
        const g = state.geometry
        state.page = clamp(page, 0, state.pages - 1)
        const el = scroller()
        const horizontal = !g.scroll || g.vertical
        const target = horizontal && state.rtl ? -(state.page * g.step) : state.page * g.step
        const axis = horizontal ? 'left' : 'top'
        const now = horizontal ? el.scrollLeft : el.scrollTop
        const reduced = isReducedMotion()
        if (!animate || !state.style.animate || Math.abs(target - now) < 1) {
            el.scrollTo({ [axis]: target, behavior: 'instant' })
            return Promise.resolve(true)
        }
        if (reduced) {
            el.scrollTo({ [axis]: target, behavior: 'instant' })
            return Promise.resolve(true)
        }
        // Smooth deceleration glide with feathered outer margins;
        // rapid presses retarget live from current scroll without queuing lag.
        const tsNow = performance.now()
        const rapid = retargeting || (tsNow - state.lastTurnAt < 260)
        state.lastTurnAt = tsNow
        const duration = rapid ? 145 : 210
        if (horizontal)
            setTurningMask(true)
        if (marginNotesFrame && typeof cancelAnimationFrame === 'function') {
            cancelAnimationFrame(marginNotesFrame)
            marginNotesFrame = 0
        }
        return new Promise(resolve => {
            const startTime = performance.now()
            const anim = { target, raf: 0, finish: resolve }
            const step = ts => {
                if (state.animation !== anim)
                    return
                const t = clamp((ts - startTime) / duration, 0, 1)
                const eased = easeTurn(t)
                el.scrollTo({ [axis]: now + (target - now) * eased, behavior: 'instant' })
                if (t < 1) {
                    anim.raf = requestAnimationFrame(step)
                } else {
                    state.animation = null
                    setTurningMask(false)
                    el.scrollTo({ [axis]: target, behavior: 'instant' })
                    if (marginNotesDirty || (state.marks && state.marks.length))
                        scheduleMarginNotes()
                    resolve(true)
                }
            }
            state.animation = anim
            anim.raf = requestAnimationFrame(step)
        })
    }

    function linearAfter(chapter) {
        const spine = state.book.spine
        const fromLinear = spine[chapter] && spine[chapter].linear
        for (let i = chapter + 1; i < spine.length; ++i)
            if (!fromLinear || spine[i].linear)
                return i
        return -1
    }

    function linearBefore(chapter) {
        const spine = state.book.spine
        const fromLinear = spine[chapter] && spine[chapter].linear
        for (let i = chapter - 1; i >= 0; --i)
            if (!fromLinear || spine[i].linear)
                return i
        return -1
    }

    function styleSignature() {
        const s = state.style
        if (!s)
            return ''
        const sz = effectiveStageSize()
        const t = s.theme || {}
        return [
            sessionId(), sz.width, sz.height,
            t.bg, t.fg, t.link, t.dark ? 1 : 0,
            s.font, s.fontScale, s.fontWeight, s.lineHeight, s.paragraphSpacing,
            s.margin, s.measure, s.justify ? 1 : 0, s.hyphenate ? 1 : 0,
            s.dropCap === false ? 0 : 1, s.layout, s.singleColumn ? 1 : 0,
            s.publisher ? 1 : 0, s.marginTop, s.marginBottom,
        ].join('|')
    }

    function invalidateWarm() {
        ++state.warmGen
        clearTimeout(state.warmTimer)
        state.warmTimer = 0
        state.warm = null
        if (standbyFrameEl && standbyFrameEl !== activeFrameEl) {
            bumpFrameGen(standbyFrameEl)
            cancelFrameLoad(standbyFrameEl)
        }
    }

    async function prepareIntoFrame(targetFrame, chapter) {
        if (!targetFrame || !state.book || !state.book.spine || !state.book.spine[chapter])
            throw new Error('Cannot load chapter: missing frame or spine entry')
        const sid = sessionId()
        const gen = state.loadGen
        const fGen = bumpFrameGen(targetFrame)
        const isStale = () => gen !== state.loadGen || sid !== sessionId() || !state.book || frameGen.get(targetFrame) !== fGen
        const url = state.book.base + state.book.spine[chapter].href
        cancelFrameLoad(targetFrame)
        await new Promise((resolve, reject) => {
            let settled = false
            let timer = 0
            const cleanup = () => {
                if (timer) {
                    clearTimeout(timer)
                    timer = 0
                }
                if (pendingFrameLoads.get(targetFrame) === abort)
                    pendingFrameLoads.delete(targetFrame)
                targetFrame.onload = null
                targetFrame.onerror = null
            }
            const finish = err => {
                if (settled)
                    return
                settled = true
                cleanup()
                if (err)
                    reject(err)
                else
                    resolve()
            }
            const abort = () => {
                const err = new Error('Chapter load cancelled')
                err.cancelled = true
                finish(err)
            }
            pendingFrameLoads.set(targetFrame, abort)
            targetFrame.onload = () => finish(null)
            targetFrame.onerror = () => finish(new Error('Failed to load chapter: ' + url))
            timer = setTimeout(() => finish(new Error('Timed out loading chapter: ' + url)), FRAME_LOAD_TIMEOUT_MS)
            try {
                targetFrame.src = url
            } catch (err) {
                finish(err)
            }
        })
        if (isStale()) {
            const err = new Error('Chapter load superseded')
            err.cancelled = true
            throw err
        }
        const doc = targetFrame.contentDocument
        if (!doc || !(doc.body || doc.documentElement))
            throw new Error('Chapter frame has no document: ' + url)
        const prep = await prepareDocument(doc, isStale)
        if (isStale()) {
            const err = new Error('Chapter preparation superseded')
            err.cancelled = true
            throw err
        }
        const size = effectiveStageSize()
        const g = computeGeometry(prep.vertical)
        applyLayoutTo(targetFrame, doc, g, prep.rtl)
        await settle(doc)
        if (isStale()) {
            const err = new Error('Chapter settle superseded')
            err.cancelled = true
            throw err
        }
        classifyImages(doc)
        fitBlocks(doc, g)
        const index = buildIndex(doc)
        const measured = measureDoc(doc, g, prep.rtl, chapter)
        return {
            frame: targetFrame,
            doc,
            chapter,
            session: sid,
            sig: styleSignature(),
            stageWidth: size.width,
            stageHeight: size.height,
            rtl: prep.rtl,
            vertical: prep.vertical,
            hyphenation: prep.hyphenation,
            hyphenatedNodes: prep.hyphenatedNodes,
            geometry: g,
            index,
            pages: measured.pages,
            labels: measured.labels,
        }
    }

    // Pre-render the adjacent chapter into the hidden standby iframe so
    // chapter-crossing page turns execute in 0 ms with zero flash.
    function scheduleWarm(dirHint = 1, delay = 45) {
        clearTimeout(state.warmTimer)
        state.warmTimer = 0
        const sf = standby()
        if (!sf || !state.book || state.chapter < 0 || !state.index || state.chapterAnim)
            return
        let target = -1
        if (dirHint < 0 && state.page === 0)
            target = linearBefore(state.chapter)
        if (target < 0 && (state.pages <= 2 || state.page >= state.pages - 2))
            target = linearAfter(state.chapter)
        if (target < 0 && state.page === 0)
            target = linearBefore(state.chapter)
        if (target < 0)
            return
        const sig = styleSignature()
        const sid = sessionId()
        if (state.warm && state.warm.chapter === target && state.warm.session === sid && state.warm.sig === sig)
            return
        const gen = ++state.warmGen
        state.warmTimer = setTimeout(() => {
            state.warmTimer = 0
            if (gen !== state.warmGen || !state.book || sid !== sessionId() || state.chapterAnim)
                return
            const back = standby()
            if (!back)
                return
            hideFrameImmediately(back)
            const entry = { chapter: target, session: sid, sig, ready: false, prepared: null, promise: null }
            state.warm = entry
            entry.promise = prepareIntoFrame(back, target).then(prepared => {
                if (gen === state.warmGen && state.warm === entry && sid === sessionId() && sig === styleSignature()) {
                    entry.prepared = prepared
                    entry.ready = true
                }
                return prepared
            }).catch(() => {
                if (state.warm === entry)
                    state.warm = null
                return null
            })
        }, delay)
    }

    // Warm the next chapter in BookScheme and Chromium's memory cache when
    // approaching the end of the current chapter so chapter turns feel instant.
    function prefetchAdjacent() {
        if (!state.book || state.chapter < 0)
            return
        if (state.pages > 2 && state.page < state.pages - 2)
            return
        const nextChapter = linearAfter(state.chapter)
        if (nextChapter < 0 || state.prefetched.has(nextChapter))
            return
        state.prefetched.add(nextChapter)
        const url = state.book.base + state.book.spine[nextChapter].href
        const kick = () => fetch(url, { priority: 'low' }).catch(() => { })
        if (typeof requestIdleCallback === 'function')
            requestIdleCallback(kick, { timeout: 600 })
        else
            setTimeout(kick, 120)
    }

    function report(automated = false) {
        hideFromHere(0)
        if (!state.index)
            return
        const offset = firstVisibleOffset()
        const backEntry = state.history.length ? state.history[state.history.length - 1] : null
        const jumped = state.justJumped
        state.justJumped = false
        state.location = {
            chapter: state.chapter,
            offset,
            end: nextPageOffset(),
            snippet: state.index.text.slice(offset, offset + 48),
            page: state.page,
            pages: state.pages,
            columns: state.geometry ? state.geometry.columns : 1,
            textInset: state.geometry ? Math.max(24, Math.round(state.geometry.left + state.geometry.gap / 2)) : 28,
            pageLabel: labelForPage(state.page),
            atEnd: state.page >= state.pages - 1 && linearAfter(state.chapter) < 0,
            rtl: state.rtl,
            canGoBack: state.history.length > 0,
            canGoForward: state.forward.length > 0,
            backChapter: backEntry ? backEntry.chapter : -1,
            backPage: backEntry ? backEntry.page : 0,
            backPageLabel: backEntry ? (backEntry.pageLabel || '') : '',
            jumped,
            automated: !!automated,
            session: sessionId(),
        }
        if (state.bridge)
            state.bridge.relocated(state.location)
        prefetchAdjacent()
    }

    function commitPrepared(prepared) {
        if (prepared.frame === standbyFrameEl && standbyFrameEl) {
            const prev = activeFrameEl
            activeFrameEl = standbyFrameEl
            standbyFrameEl = prev
        }
        state.chapter = prepared.chapter
        state.stageWidth = prepared.stageWidth
        state.stageHeight = prepared.stageHeight
        state.rtl = prepared.rtl
        state.vertical = prepared.vertical
        state.hyphenation = prepared.hyphenation
        state.hyphenatedNodes = prepared.hyphenatedNodes
        state.geometry = prepared.geometry
        state.index = prepared.index
        state.pages = prepared.pages
        state.labels = prepared.labels
        const vp = viewport()
        if (vp) {
            const g = prepared.geometry
            vp.style.left = g.left + 'px'
            vp.style.top = g.top + 'px'
            vp.style.width = g.width + 'px'
            vp.style.height = g.height + 'px'
            const feather = Math.min(44, Math.max(16, Math.floor(g.gap / 2 - 4)))
            vp.style.setProperty('--cb-feather', feather + 'px')
        }
        if (activeFrameEl && activeFrameEl.removeAttribute)
            activeFrameEl.removeAttribute('aria-hidden')
    }

    function animateChapterSwap(oldFrame, newFrame, dir, animate) {
        const reduced = isReducedMotion()
        const g = state.geometry
        if (!animate || !state.style.animate || !oldFrame || oldFrame === newFrame) {
            clearFrameVisual(newFrame)
            if (newFrame && newFrame.classList)
                newFrame.classList.add('shown')
            if (oldFrame && oldFrame !== newFrame)
                hideFrameImmediately(oldFrame)
            return Promise.resolve()
        }
        const tsNow = performance.now()
        const rapid = tsNow - state.lastTurnAt < 260
        state.lastTurnAt = tsNow

        if (reduced || dir === 0) {
            const duration = reduced ? 105 : 145
            oldFrame.classList.remove('shown')
            oldFrame.classList.add('outgoing')
            oldFrame.style.opacity = '1'
            newFrame.classList.add('shown')
            newFrame.style.opacity = '0'
            return new Promise(resolve => {
                const startTime = performance.now()
                const anim = { oldFrame, newFrame, raf: 0, finish: resolve }
                const step = ts => {
                    if (state.chapterAnim !== anim)
                        return
                    const t = clamp((ts - startTime) / duration, 0, 1)
                    const eased = easeTurn(t)
                    newFrame.style.opacity = eased.toFixed(3)
                    oldFrame.style.opacity = (1 - eased).toFixed(3)
                    if (t < 1) {
                        anim.raf = requestAnimationFrame(step)
                    } else {
                        state.chapterAnim = null
                        hideFrameImmediately(oldFrame)
                        clearFrameVisual(newFrame)
                        newFrame.classList.add('shown')
                        if (marginNotesDirty)
                            scheduleMarginNotes()
                        resolve()
                    }
                }
                state.chapterAnim = anim
                anim.raf = requestAnimationFrame(step)
            })
        }

        if (g.scroll && !g.vertical) {
            const duration = rapid ? 135 : 180
            const travel = 28
            oldFrame.classList.remove('shown')
            oldFrame.classList.add('outgoing')
            oldFrame.style.willChange = 'transform, opacity'
            newFrame.classList.add('shown')
            newFrame.style.willChange = 'transform, opacity'
            newFrame.style.opacity = '0'
            newFrame.style.transform = `translate3d(0, ${(dir * travel).toFixed(1)}px, 0)`
            return new Promise(resolve => {
                const startTime = performance.now()
                const anim = { oldFrame, newFrame, raf: 0, finish: resolve }
                const step = ts => {
                    if (state.chapterAnim !== anim)
                        return
                    const t = clamp((ts - startTime) / duration, 0, 1)
                    const eased = easeTurn(t)
                    oldFrame.style.opacity = (1 - eased).toFixed(3)
                    oldFrame.style.transform = `translate3d(0, ${(-dir * travel * 0.6 * eased).toFixed(2)}px, 0)`
                    newFrame.style.opacity = eased.toFixed(3)
                    newFrame.style.transform = `translate3d(0, ${(dir * travel * (1 - eased)).toFixed(2)}px, 0)`
                    if (t < 1) {
                        anim.raf = requestAnimationFrame(step)
                    } else {
                        state.chapterAnim = null
                        hideFrameImmediately(oldFrame)
                        clearFrameVisual(newFrame)
                        newFrame.classList.add('shown')
                        if (marginNotesDirty)
                            scheduleMarginNotes()
                        resolve()
                    }
                }
                state.chapterAnim = anim
                anim.raf = requestAnimationFrame(step)
            })
        }

        // Full-step horizontal GPU slide matching in-chapter turn geometry,
        // velocity, easing, and feathered margins so chapter boundaries vanish.
        const sign = state.rtl ? -dir : dir
        const dist = g.step
        const duration = rapid ? 145 : 210
        oldFrame.classList.remove('shown')
        oldFrame.classList.add('outgoing')
        oldFrame.style.willChange = 'transform'
        oldFrame.style.transform = 'translate3d(0px, 0, 0)'
        newFrame.classList.add('shown')
        newFrame.style.willChange = 'transform'
        newFrame.style.transform = `translate3d(${(sign * dist).toFixed(2)}px, 0, 0)`
        setTurningMask(true)
        return new Promise(resolve => {
            const startTime = performance.now()
            const anim = { oldFrame, newFrame, raf: 0, finish: resolve }
            const step = ts => {
                if (state.chapterAnim !== anim)
                    return
                const t = clamp((ts - startTime) / duration, 0, 1)
                const offset = dist * easeTurn(t)
                oldFrame.style.transform = `translate3d(${(-sign * offset).toFixed(2)}px, 0, 0)`
                newFrame.style.transform = `translate3d(${(sign * (dist - offset)).toFixed(2)}px, 0, 0)`
                if (t < 1) {
                    anim.raf = requestAnimationFrame(step)
                } else {
                    state.chapterAnim = null
                    setTurningMask(false)
                    hideFrameImmediately(oldFrame)
                    clearFrameVisual(newFrame)
                    newFrame.classList.add('shown')
                    if (marginNotesDirty)
                        scheduleMarginNotes()
                    resolve()
                }
            }
            state.chapterAnim = anim
            anim.raf = requestAnimationFrame(step)
        })
    }

    async function loadChapter(chapter) {
        closeNote()
        const oldFrame = frame()
        const sf = standby()
        const hasVisible = state.chapter >= 0 && !!state.index && oldFrame.classList.contains('shown')
        if (sf && hasVisible) {
            const sid = sessionId()
            const sig = styleSignature()
            let prepared = null
            if (state.warm && state.warm.chapter === chapter && state.warm.session === sid && state.warm.sig === sig) {
                const warm = state.warm
                state.warm = null
                prepared = warm.ready ? warm.prepared : await warm.promise
            } else {
                invalidateWarm()
                hideFrameImmediately(sf)
                prepared = await prepareIntoFrame(sf, chapter)
            }
            if (prepared && prepared.sig === styleSignature() && prepared.session === sessionId()) {
                commitPrepared(prepared)
                restoreDecorations()
                return { swapped: true, oldFrame, newFrame: prepared.frame }
            }
            invalidateWarm()
            hideFrameImmediately(sf)
            const fresh = await prepareIntoFrame(sf, chapter)
            commitPrepared(fresh)
            restoreDecorations()
            return { swapped: true, oldFrame, newFrame: fresh.frame }
        }
        // First chapter on open(), or single-frame fallback (Node VM harness).
        invalidateWarm()
        hideFrameImmediately(oldFrame)
        const prepared = await prepareIntoFrame(oldFrame, chapter)
        commitPrepared(prepared)
        restoreDecorations()
        return { swapped: false, oldFrame: null, newFrame: oldFrame }
    }

    // Compact 22×22 note badges beside noted highlights in the outer margin
    // (02_reading.html); clicking opens the mark popover/editor. Badges on one
    // side stack downwards rather than overlap.
    const marginNoteMinimum = 34
    let marginNotesFrame = 0
    let marginNotesDirty = false
    function scheduleMarginNotes() {
        if (state.animation || state.chapterAnim) {
            marginNotesDirty = true
            return
        }
        if (marginNotesFrame)
            return
        marginNotesDirty = false
        marginNotesFrame = requestAnimationFrame(() => {
            marginNotesFrame = 0
            if (state.animation || state.chapterAnim) {
                marginNotesDirty = true
                return
            }
            layoutMarginNotes()
        })
    }
    function clearMarginNotes() {
        marginNotesDirty = false
        if (marginNotesFrame && typeof cancelAnimationFrame === 'function') {
            cancelAnimationFrame(marginNotesFrame)
            marginNotesFrame = 0
        }
        for (const old of marginCards)
            old.remove()
        marginCards = []
    }
    let marginCards = []
    function layoutMarginNotes() {
        for (const old of marginCards)
            old.remove()
        marginCards = []
        const noted = (state.marks || []).filter(span => span.noted && span.note)
        if (!noted.length || !state.index || state.vertical || state.style.marginNotes === false)
            return
        const frameRect = frame().getBoundingClientRect()
        const g = state.geometry
        const textLeft = frameRect.left + g.gap / 2, textRight = frameRect.left + frameRect.width - g.gap / 2
        const cards = []
        for (const span of noted) {
            const range = rangeFor(span.start, span.end)
            if (!range)
                continue
            const line = [...range.getClientRects()].find(r => r.width > 0 && r.height > 0
                && r.right > 0 && r.left < frameRect.width && r.bottom > 0 && r.top < frameRect.height)
            if (!line)
                continue
            const leftPage = g.columns > 1 && (line.left + line.right) / 2 < frameRect.width / 2
            const room = leftPage ? textLeft - 8 : window.innerWidth - textRight - 8
            if (room < marginNoteMinimum)
                continue
            cards.push({ span, line, leftPage })
        }
        cards.sort((a, b) => a.line.top - b.line.top)
        const bottoms = { left: -Infinity, right: -Infinity }
        for (const { span, line, leftPage } of cards) {
            const badge = document.createElement('button')
            badge.type = 'button'
            badge.className = 'margin-note-badge'
            badge.title = span.note
            badge.setAttribute('aria-label', 'Note: ' + span.note)
            badge.innerHTML = '<svg width="12" height="12" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="2" stroke-linecap="round" aria-hidden="true"><path d="M5 7h14M5 12h14M5 17h8"/></svg>'
            const badgeSize = 22
            const left = leftPage
                ? Math.max(8, textLeft - 14 - badgeSize)
                : Math.min(window.innerWidth - badgeSize - 8, textRight + 14)
            badge.style.left = left + 'px'
            const mark = state.style.theme['mark' + span.color.charAt(0).toUpperCase() + span.color.slice(1)]
            if (mark)
                badge.style.setProperty('--cb-mark', mark)
            badge.addEventListener('click', event => {
                event.preventDefault()
                event.stopPropagation()
                if (state.bridge)
                    state.bridge.markClicked(span.id, { x: frameRect.left + line.left, y: frameRect.top + line.top,
                                                        width: line.width, height: line.height, session: sessionId() })
            })
            overlay().appendChild(badge)
            marginCards.push(badge)
            const side = leftPage ? 'left' : 'right'
            const top = Math.max(frameRect.top + line.top + Math.max(0, (line.height - badgeSize) / 2), bottoms[side] + 6)
            badge.style.top = top + 'px'
            bottoms[side] = top + badgeSize
        }
    }

    // A chapter's highlights, search hits and spoken sentence, drawn again
    // after it's laid out anew; a different chapter starts with none.
    function restoreDecorations() {
        scheduleMarginNotes()
        if (state.decorated !== state.chapter) {
            state.decorations = {}
            state.decorated = state.chapter
            return
        }
        for (const [name, spans] of Object.entries(state.decorations || {}))
            api.highlight(name, spans)
    }

    // Shows a place: {chapter, offset/snippet, fragment, pageLabel, end, fraction}.
    async function show(place, animate, dir = 0) {
        const wasEmpty = state.chapter < 0 || !state.index
        let loaded = null
        if (place.chapter !== state.chapter || !state.index)
            loaded = await loadChapter(place.chapter)
        let page = 0
        if (place.end) {
            page = state.pages - 1
        } else if (place.pageLabel) {
            const target = (state.book.pageTargets || []).find(t => t.chapter === place.chapter && t.label === place.pageLabel)
            page = target ? pageOfElement(elementFor(target.fragment)) : 0
        } else if (place.fragment) {
            page = pageOfElement(elementFor(place.fragment))
        } else if (place.offset !== undefined && place.offset !== null) {
            page = pageOfOffset(resolveOffset(place.offset, place.snippet))
        } else if (place.fraction !== undefined) {
            page = Math.floor(place.fraction * state.pages)
        }
        if (loaded && loaded.swapped) {
            // Scroll the hidden incoming chapter to its destination page BEFORE
            // revealing it so backward chapter turns never flash page 0.
            await turnTo(page, false)
            await animateChapterSwap(loaded.oldFrame, loaded.newFrame, dir, animate)
        } else {
            await turnTo(page, loaded ? false : animate)
            const f = frame()
            clearFrameVisual(f)
            if (wasEmpty && state.style && state.style.animate && !isReducedMotion() && standby())
                f.classList.add('reveal')
            f.classList.add('shown')
        }
        report(!!place.automated)
        scheduleWarm(dir < 0 ? -1 : 1)
    }

    function snapshotLocation() {
        if (!state.location)
            return null
        return {
            chapter: state.location.chapter,
            offset: state.location.offset,
            snippet: state.location.snippet,
            page: state.location.page,
            pageLabel: state.location.pageLabel || '',
        }
    }

    function remember() {
        const snap = snapshotLocation()
        if (!snap)
            return
        const top = state.history[state.history.length - 1]
        if (!top || top.chapter !== snap.chapter || Math.abs(top.offset - snap.offset) > 40)
            state.history.push(snap)
        if (state.history.length > 50)
            state.history.shift()
        state.forward = []
        state.justJumped = true
    }

    // --- Links and notes -------------------------------------------------------

    function hrefOf(anchor) {
        return anchor.getAttribute('href') || anchor.getAttributeNS(XLINK, 'href') || ''
    }

    function spineIndexOf(url) {
        const base = new URL(state.book.base)
        if (url.origin !== base.origin || !url.pathname.startsWith(base.pathname))
            return -1
        const path = safeDecodeURI(url.pathname.slice(base.pathname.length))
        return state.book.spine.findIndex(item => safeDecodeURI(item.href) === path)
    }

    // Note references are marked as such in good books; in others they're a
    // short marker (a number, an asterisk, a dagger) set apart from the
    // text, never a heading or a contents entry.
    function isNoteReference(anchor) {
        const type = (anchor.getAttributeNS(OPS, 'type') || anchor.getAttribute('epub:type') || '') + ' ' +
                     (anchor.getAttribute('role') || '')
        if (/noteref|doc-noteref|doc-biblioref/.test(type))
            return true
        if (anchor.closest('h1, h2, h3, h4, h5, h6, nav, header, [role="doc-toc"]'))
            return false
        const text = anchor.textContent.trim()
        const marker = text.length <= 5 && /^[\[(]?([0-9]{1,3}|[*†‡§¶#]+|[a-z]|[ivx]{1,4})[\])]?$/.test(text)
        if (marker || anchor.closest('sup, sub'))
            return true
        return /(^|[\s_-])(fn|note|noteref|footnote|endnote)/i.test(`${anchor.getAttribute('class') || ''} ${anchor.id || ''}`)
    }

    async function documentAt(url, chapter) {
        if (chapter === state.chapter)
            return chapterDocument()
        const response = await fetch(url.origin + url.pathname)
        const text = await response.text()
        const type = (response.headers.get('content-type') || 'application/xhtml+xml').split(';')[0]
        const parser = new DOMParser()
        const parsed = parser.parseFromString(text, type === 'text/html' ? 'text/html' : 'application/xhtml+xml')
        if (type !== 'text/html' && parsed.querySelector('parsererror'))
            return parser.parseFromString(text, 'text/html')
        return parsed
    }

    // The note's own text: its block, without the link back to the text.
    function noteContent(target, sourcePath) {
        let element = target
        const thin = element.textContent.trim().length < 2 || ['a', 'span', 'sup', 'sub'].includes(element.localName)
        if (thin)
            element = element.closest('li, p, aside, div, section, dd, dt, td, blockquote') || element.parentElement || element
        if (!element || !element.textContent.trim())
            return null
        const clone = element.cloneNode(true)
        for (const link of [...clone.querySelectorAll('a')]) {
            const href = hrefOf(link)
            const text = link.textContent.trim()
            const isBackArrow = /^[\s↩↑⮐⤴]+$|^(back|return)$/i.test(text)
            const pointsBack = !!(href && sourcePath && safeDecodeURI(href.split('#')[0]).endsWith(sourcePath))
            const isMarker = text.length <= 6 && /^[\s↩↑⮐⤴\[\]()0-9*†‡§¶.]+$/.test(text)
            if (isBackArrow || (pointsBack && isMarker)) {
                link.remove()
            } else {
                const span = link.ownerDocument.createElementNS('http://www.w3.org/1999/xhtml', 'span')
                span.textContent = link.textContent
                link.replaceWith(span)
            }
        }
        for (const el of [...clone.querySelectorAll('script, style, iframe, object, embed, form, meta, link, base, audio, video, svg')])
            el.remove()
        for (const el of [clone, ...clone.querySelectorAll('*')]) {
            if (!el.attributes)
                continue
            for (const attr of [...el.attributes]) {
                if (/^on/i.test(attr.name))
                    el.removeAttribute(attr.name)
            }
        }
        return new XMLSerializer().serializeToString(clone)
    }

    function noteCss() {
        const s = state.style, t = s.theme
        const safeFont = sanitizeFontFamily(s.font)
        const scale = Number.isFinite(Number(s.fontScale)) ? clamp(Number(s.fontScale), 0.5, 2.5) : 1.0
        return `:root { color-scheme: ${t.dark ? 'dark' : 'light'}; }
                html, body { margin: 0; padding: 0; background: transparent; color: ${t.fg}; }
                body { font-family: ${safeFont ? `"${safeFont}", ` : ''}"Literata", serif;
                       font-size: ${15 * Math.min(1.3, scale)}px; line-height: 1.5; overflow-wrap: anywhere; }
                body * { color: inherit !important; background: transparent !important; font-family: inherit !important; }
                p { margin: 0 0 .5em; text-indent: 0 !important; }
                img { max-width: 100%; height: auto; }
                @font-face { font-family: "Literata"; src: url("clothbound://local/app/fonts/Literata.ttf"); font-weight: 200 900; }
                @font-face { font-family: "Literata"; src: url("clothbound://local/app/fonts/Literata-Italic.ttf"); font-style: italic; font-weight: 200 900; }`
    }

    function closeNote() {
        if (!state.note)
            return false
        state.note.remove()
        state.note = null
        return true
    }

    const NOTE_CSP = "default-src 'self' data: blob:; script-src 'none'; frame-src 'none'; object-src 'none'; form-action 'none'"

    async function showNote(anchor, url, chapter, fragment) {
        let doc
        try {
            doc = await documentAt(url, chapter)
        } catch (error) {
            return false
        }
        const target = doc.getElementById(fragment) || doc.querySelector(`[name="${CSS.escape(fragment)}"]`)
        if (!target)
            return false
        const sourceDocumentPath = safeDecodeURI(new URL(chapterDocument().URL).pathname.split('/').pop())
        const html = noteContent(target, sourceDocumentPath)
        if (!html)
            return false

        closeNote()
        const t = state.style.theme
        const note = document.createElement('div')
        note.className = 'note'
        const view = document.createElement('iframe')
        view.setAttribute('sandbox', 'allow-same-origin')
        view.style.colorScheme = t.dark ? 'dark' : 'light'
        view.srcdoc = `<!doctype html><html dir="${state.rtl ? 'rtl' : 'ltr'}"><head><meta http-equiv="Content-Security-Policy" content="${escapeAttr(NOTE_CSP)}"><base href="${escapeAttr(url.origin + url.pathname)}"><style>${noteCss()}</style></head><body>${html}</body></html>`
        const actions = document.createElement('div')
        actions.className = 'actions'
        const go = document.createElement('button')
        go.textContent = state.style.strings.goToNote
        go.addEventListener('click', () => {
            closeNote()
            run(async () => {
                remember()
                await show({ chapter, fragment }, false)
            })
        })
        actions.appendChild(go)
        note.appendChild(view)
        note.appendChild(actions)
        overlay().appendChild(note)
        state.note = note

        // Beside the reference: below it when there's room, else above.
        const frameRect = frame().getBoundingClientRect()
        const rect = anchor.getBoundingClientRect()
        const width = Math.min(440, window.innerWidth - 32)
        note.style.width = width + 'px'
        const x = clamp(frameRect.left + rect.left - 40, 16, window.innerWidth - width - 16)
        note.style.left = x + 'px'
        view.addEventListener('load', async () => {
            const content = view.contentDocument
            if (!content || state.note !== note)
                return
            try { await content.fonts.ready } catch (e) { }
            if (state.note !== note)
                return
            const height = Math.min(window.innerHeight * 0.45, content.documentElement.scrollHeight + 2)
            view.style.height = height + 'px'
            const below = frameRect.top + rect.bottom + 10
            const total = note.offsetHeight
            const y = below + total < window.innerHeight - 12 ? below : Math.max(12, frameRect.top + rect.top - total - 10)
            note.style.top = y + 'px'
            requestAnimationFrame(() => note.classList.add('shown'))
        })
        return true
    }

    async function follow(anchor) {
        const href = hrefOf(anchor)
        if (!href)
            return
        const url = new URL(href, anchor.ownerDocument.baseURI)
        if (url.protocol !== 'clothbound:') {
            if (state.bridge)
                state.bridge.openExternal(url.href)
            return
        }
        const chapter = spineIndexOf(url)
        if (chapter < 0)
            return
        const fragment = safeDecodeURI(url.hash.slice(1))
        if (fragment && isNoteReference(anchor) && await showNote(anchor, url, chapter, fragment))
            return
        await run(async () => {
            remember()
            await show({ chapter, fragment }, chapter === state.chapter)
        })
    }

    // --- Input ---------------------------------------------------------------

    function captionFor(media) {
        const figure = media.closest ? media.closest('figure') : null
        const figcap = figure ? figure.querySelector('figcaption') : null
        const figText = figcap ? figcap.textContent.replace(/\s+/g, ' ').trim() : ''
        const alt = (media.getAttribute('alt') || media.getAttribute('aria-label') || media.getAttribute('title') || '').trim()
        return figText || alt
    }

    function toBase64Utf8(text) {
        const bytes = new TextEncoder().encode(text)
        let binary = ''
        for (let i = 0; i < bytes.length; i += 0x8000)
            binary += String.fromCharCode(...bytes.subarray(i, i + 0x8000))
        return btoa(binary)
    }

    function clampSvgDim(rawAttr, fallback) {
        const parsed = typeof rawAttr === 'string' && !rawAttr.trim().endsWith('%') ? parseFloat(rawAttr) : NaN
        const base = Number.isFinite(parsed) && parsed > 0 ? parsed : fallback
        return Math.max(1, Math.min(2048, Math.round(base || 600)))
    }

    function extractImage(media) {
        const rect = media.getBoundingClientRect()
        const caption = captionFor(media)
        if (media.localName === 'svg') {
            const inner = media.querySelector('image')
            if (inner) {
                const href = inner.getAttribute('href') || inner.getAttributeNS(XLINK, 'href') || ''
                if (href) {
                    try {
                        const resolved = new URL(href, media.ownerDocument.baseURI)
                        if (resolved.protocol === 'clothbound:' || resolved.protocol === 'data:')
                            return { url: resolved.href, caption, session: sessionId() }
                    } catch (e) { }
                }
            }
            if (rect.width < 32 && rect.height < 32)
                return null
            const clone = media.cloneNode(true)
            for (const bad of [...clone.querySelectorAll('script, foreignObject, iframe, object, embed, audio, video, meta, link, base')])
                bad.remove()
            for (const imgEl of [...clone.querySelectorAll('image, feImage')]) {
                const href = (imgEl.getAttribute('href') || imgEl.getAttributeNS(XLINK, 'href') || '').trim()
                if (!/^data:image\/(?:png|jpe?g|webp|gif|bmp|avif);base64,/i.test(href))
                    imgEl.remove()
            }
            for (const el of [clone, ...clone.querySelectorAll('*')]) {
                if (!el.attributes)
                    continue
                for (const attr of [...el.attributes]) {
                    if (/^on/i.test(attr.name))
                        el.removeAttribute(attr.name)
                }
            }
            clone.setAttribute('xmlns', 'http://www.w3.org/2000/svg')
            if (!clone.getAttribute('viewBox') && rect.width > 0 && rect.height > 0)
                clone.setAttribute('viewBox', `0 0 ${Math.round(rect.width)} ${Math.round(rect.height)}`)
            let w = clampSvgDim(clone.getAttribute('width'), Math.max(120, rect.width || 600))
            let h = clampSvgDim(clone.getAttribute('height'), Math.max(120, rect.height || 600))
            const rawW = parseFloat(clone.getAttribute('width') || '')
            const rawH = parseFloat(clone.getAttribute('height') || '')
            if (Number.isFinite(rawW) && Number.isFinite(rawH) && rawW > 0 && rawH > 0 && (rawW > 2048 || rawH > 2048)) {
                const scale = 2048 / Math.max(rawW, rawH)
                w = Math.max(1, Math.round(rawW * scale))
                h = Math.max(1, Math.round(rawH * scale))
            }
            clone.setAttribute('width', String(w))
            clone.setAttribute('height', String(h))
            const xml = new XMLSerializer().serializeToString(clone)
            if (xml.length > 4 * 1024 * 1024)
                return null
            return { dataUrl: 'data:image/svg+xml;base64,' + toBase64Utf8(xml), caption, session: sessionId() }
        }
        if (media.localName === 'img') {
            if (rect.width < 32 && rect.height < 32 && (media.naturalWidth || 0) < 48 && (media.naturalHeight || 0) < 48)
                return null
            const url = media.currentSrc || media.src || ''
            if (!url || (!url.startsWith('clothbound:') && !/^data:image\//i.test(url)))
                return null
            return { url, caption, session: sessionId() }
        }
        return null
    }

    function onChapterClick(event) {
        const doc = event.currentTarget
        if (state.note && !event.target.closest?.('.note')) {
            closeNote()
            event.preventDefault()
            return
        }
        // Always prevent default navigation on chapter anchors BEFORE selection /
        // double-click guards so double-clicking a link can never hijack the iframe.
        const anchor = event.target && event.target.closest ? event.target.closest('a[href], area[href], a') : null
        if (anchor && hrefOf(anchor)) {
            event.preventDefault()
            event.stopPropagation()
            const selection = doc.getSelection()
            if ((selection && !selection.isCollapsed) || event.detail > 1)
                return
            follow(anchor)
            return
        }
        const selection = doc.getSelection()
        if (selection && !selection.isCollapsed)
            return
        if (event.detail > 1)
            return
        const mark = markAtPoint(doc, event.clientX, event.clientY)
        if (mark) {
            event.preventDefault()
            const range = rangeFor(mark.start, mark.end)
            let rect = { left: event.clientX, top: event.clientY, width: 0, height: 0 }
            if (range) {
                const rects = [...range.getClientRects()].filter(r => r.width > 0 && r.height > 0)
                rect = rects.find(r => event.clientX >= r.left - 4 && event.clientX <= r.right + 4
                                    && event.clientY >= r.top - 4 && event.clientY <= r.bottom + 4)
                    || rects[0] || range.getBoundingClientRect()
            }
            const frameRect = frame().getBoundingClientRect()
            if (state.bridge)
                state.bridge.markClicked(mark.id, { x: frameRect.left + rect.left, y: frameRect.top + rect.top,
                                                    width: rect.width, height: rect.height, session: sessionId() })
            return
        }
        const media = event.target.closest ? event.target.closest('img, svg') : null
        if (media && state.bridge && state.bridge.imageClicked) {
            const info = extractImage(media)
            if (info) {
                event.preventDefault()
                event.stopPropagation()
                state.bridge.imageClicked(info)
                return
            }
        }
        tap()
    }

    // The highlight under a point, if any.
    function markAtPoint(doc, x, y) {
        if (!state.marks || !state.marks.length)
            return null
        let node = null, index = 0
        if (doc.caretPositionFromPoint) {
            const position = doc.caretPositionFromPoint(x, y)
            if (position) {
                node = position.offsetNode
                index = position.offset
            }
        } else if (doc.caretRangeFromPoint) {
            const range = doc.caretRangeFromPoint(x, y)
            if (range) {
                node = range.startContainer
                index = range.startOffset
            }
        }
        const offset = node ? offsetOf(node, index) : null
        if (offset === null)
            return null
        return state.marks.find(span => offset >= span.start && offset < span.end) || null
    }

    // Plain clicks anywhere on the page toggle chrome without turning pages,
    // so clicking or double-clicking near left/right text edges never flips
    // the page accidentally. Page turns stay intentional (keyboard, wheel /
    // trackpad swipe, progress scrubber, or footer prev/next buttons).
    function tap() {
        if (state.bridge)
            state.bridge.tapped('center')
    }

    let wheelTotal = 0, wheelQuietUntil = 0, wheelReset = 0
    let swipe = null, swipeEnd = 0

    function clearSwipe() {
        clearTimeout(swipeEnd)
        swipeEnd = 0
        swipe = null
    }

    // A sideways swipe on a touchpad moves the page with the fingers; when
    // they lift it settles on the next page, or back if it went only a little.
    // Serialized through state.queue so swipe settlement never races with
    // queued navigation, chapter swaps, or relayouts.
    function settleSwipe() {
        swipeEnd = 0
        if (!swipe)
            return
        const active = swipe
        swipe = null
        const moved = scroller().scrollLeft - active.from
        const rawDelta = active.delta
        const page = active.page
        return run(async () => {
            if (!state.index || !state.geometry || state.geometry.scroll
                || state.chapter !== active.chapter || sessionId() !== active.session)
                return
            // At page 0 or the final page, scrollLeft clamps to the edge; fall
            // back to accumulated deltaX so swiping still crosses chapter bounds.
            const sign = state.rtl ? -1 : 1
            const effective = (Math.abs(moved) > 1 ? moved : rawDelta) * sign
            const threshold = state.geometry.step * 0.12
            const forward = effective > threshold, backward = effective < -threshold
            if (forward || backward)
                wheelQuietUntil = performance.now() + 320
            if (forward && page + 1 >= state.pages) {
                await turnTo(page, true)
                const chapter = linearAfter(state.chapter)
                if (chapter >= 0) {
                    if (state.bridge)
                        state.bridge.tapped('turn')
                    emitPageTurn(1)
                    await show({ chapter, offset: 0 }, true, 1)
                } else {
                    report()
                }
                return
            }
            if (backward && page === 0) {
                await turnTo(page, true)
                const chapter = linearBefore(state.chapter)
                if (chapter >= 0) {
                    if (state.bridge)
                        state.bridge.tapped('turn')
                    emitPageTurn(-1)
                    await show({ chapter, end: true }, true, -1)
                }
                return
            }
            const target = clamp(forward ? page + 1 : backward ? page - 1 : page, 0, state.pages - 1)
            if (target !== page) {
                if (state.bridge)
                    state.bridge.tapped('turn')
                emitPageTurn(target > page ? 1 : -1)
            }
            const settled = await turnTo(target, true)
            if (settled) {
                report()
                scheduleWarm(target > page ? 1 : -1)
            }
        })
    }

    function onWheel(event) {
        if (!state.geometry)
            return
        if (!state.geometry.scroll && event.deltaMode === 0 && Math.abs(event.deltaX) > Math.abs(event.deltaY)) {
            event.preventDefault()
            if (!swipe && (performance.now() < wheelQuietUntil || state.navBusy > 0 || state.chapterAnim))
                return
            const el = scroller()
            if (!swipe) {
                cancelAnimation()
                swipe = { from: el.scrollLeft, page: state.page, chapter: state.chapter, session: sessionId(), delta: 0 }
            }
            swipe.delta += event.deltaX
            // Never more than a page either way.
            const step = state.geometry.step
            const next = clamp(el.scrollLeft + event.deltaX, swipe.from - step, swipe.from + step)
            el.scrollTo({ left: next, behavior: 'instant' })
            clearTimeout(swipeEnd)
            swipeEnd = setTimeout(settleSwipe, 90)
            return
        }
        if (state.geometry.scroll) {
            const el = scroller()
            if (state.geometry.vertical) {
                const raw = Math.abs(event.deltaX) > Math.abs(event.deltaY)
                    ? event.deltaX : (state.rtl ? -event.deltaY : event.deltaY)
                const atStart = state.rtl ? el.scrollLeft >= -1 && raw > 0 : el.scrollLeft <= 1 && raw < 0
                const maxScroll = Math.max(0, el.scrollWidth - el.clientWidth)
                const atEnd = state.rtl ? el.scrollLeft <= -maxScroll + 2 && raw < 0 : el.scrollLeft >= maxScroll - 2 && raw > 0
                if (!atStart && !atEnd) {
                    event.preventDefault()
                    el.scrollLeft += raw
                    clearTimeout(wheelReset)
                    wheelReset = setTimeout(() => {
                        state.page = clamp(Math.floor((Math.abs(el.scrollLeft) + 1) / state.geometry.step), 0, state.pages - 1)
                        report()
                    }, 180)
                    return
                }
            } else {
                const atTop = el.scrollTop <= 0 && event.deltaY < 0
                const atBottom = el.scrollTop + el.clientHeight >= el.scrollHeight - 2 && event.deltaY > 0
                if (!atTop && !atBottom) {
                    clearTimeout(wheelReset)
                    wheelReset = setTimeout(() => {
                        state.page = pageAtPosition(0, el.scrollTop)
                        report()
                    }, 180)
                    return
                }
            }
        }
        event.preventDefault()
        const now = performance.now()
        if (now < wheelQuietUntil)
            return
        const scale = event.deltaMode === 1 ? 16 : event.deltaMode === 2 ? 400 : 1
        const horiz = Math.abs(event.deltaX) > Math.abs(event.deltaY)
        const delta = (horiz ? event.deltaX * (state.rtl ? -1 : 1) : event.deltaY) * scale
        wheelTotal += delta
        clearTimeout(wheelReset)
        wheelReset = setTimeout(() => { wheelTotal = 0 }, 200)
        if (Math.abs(wheelTotal) >= 40) {
            if (state.bridge)
                state.bridge.tapped('turn')
            wheelTotal > 0 ? api.next() : api.prev()
            wheelTotal = 0
            wheelQuietUntil = now + (state.geometry.scroll ? 550 : 300)
        }
    }

    // The window handles keys; these only reach the page if it took the
    // focus, so they are passed on rather than scrolling the page.
    function onKey(event) {
        if (!state.bridge || event.isComposing)
            return
        const modifiers = (event.shiftKey ? 1 : 0) | (event.ctrlKey ? 2 : 0) | (event.altKey ? 4 : 0) | (event.metaKey ? 8 : 0)
        if (event.ctrlKey && (event.key === 'c' || event.key === 'C'))
            return
        event.preventDefault()
        event.stopPropagation()
        state.bridge.keyPressed(event.key, modifiers)
    }

    let selectionTimer = 0
    function onSelection() {
        clearTimeout(selectionTimer)
        selectionTimer = setTimeout(() => {
            if (!state.bridge || !state.index)
                return
            const selection = chapterDocument().getSelection()
            if (!selection || selection.isCollapsed || !selection.rangeCount) {
                state.bridge.selectionChanged({ session: sessionId() })
                return
            }
            const range = selection.getRangeAt(0)
            const start = offsetOf(range.startContainer, range.startOffset)
            const end = offsetOf(range.endContainer, range.endOffset)
            if (start === null || end === null || end <= start) {
                state.bridge.selectionChanged({ session: sessionId() })
                return
            }
            let rect = range.getBoundingClientRect()
            if (state.geometry && rect.width > state.geometry.column * 1.1) {
                const rects = [...range.getClientRects()].filter(r => r.width > 0 && r.height > 0 && r.right > 0 && r.left < state.geometry.width)
                if (rects.length)
                    rect = rects[0]
            }
            const frameRect = frame().getBoundingClientRect()
            state.bridge.selectionChanged({
                chapter: state.chapter,
                start, end,
                text: selection.toString().split(SHY).join(''),
                x: frameRect.left + rect.left, y: frameRect.top + rect.top,
                width: rect.width, height: rect.height,
                session: sessionId(),
            })
        }, 220)
    }

    let resizeTimer = 0
    let refreshGen = 0
    let refreshCleanupTimer = 0
    let refreshParity = false
    let paintProbe = null
    function paintProbeElement() {
        if (!paintProbe && document.body) {
            paintProbe = document.createElement('div')
            paintProbe.id = 'cb-paint-probe'
            paintProbe.setAttribute('aria-hidden', 'true')
            paintProbe.style.cssText = 'position:fixed;right:0;bottom:0;width:1px;height:1px;pointer-events:none;z-index:2147483647;'
            document.body.appendChild(paintProbe)
        }
        return paintProbe
    }
    function clearRefreshStyles() {
        clearTimeout(refreshCleanupTimer)
        refreshCleanupTimer = 0
        if (paintProbe)
            paintProbe.style.backgroundColor = ''
    }
    function scheduleResizeCheck(delay) {
        clearTimeout(resizeTimer)
        resizeTimer = setTimeout(() => {
            resizeTimer = 0
            run(relayout)
        }, delay)
    }
    function onResize() {
        const s = stage()
        if (s && state.stageWidth > 0 && state.stageHeight > 0) {
            const w = s.clientWidth, h = s.clientHeight
            if (w === state.stageWidth && h === state.stageHeight) {
                clearTimeout(resizeTimer)
                resizeTimer = 0
                return
            }
            if (isNudgeGuarded() && isNudgeDelta(w, h)) {
                const remaining = Math.max(120, Math.ceil(state.nudgeGuardUntil - performance.now()) + 20)
                scheduleResizeCheck(remaining)
                return
            }
        }
        scheduleResizeCheck(120)
    }

    async function relayout() {
        if (!state.index || !state.location)
            return
        const s = stage()
        if (s && state.stageWidth > 0 && state.stageHeight > 0) {
            const w = s.clientWidth, h = s.clientHeight
            if (w === state.stageWidth && h === state.stageHeight)
                return
            if (isNudgeGuarded() && isNudgeDelta(w, h)) {
                const remaining = Math.max(20, Math.ceil(state.nudgeGuardUntil - performance.now()) + 20)
                scheduleResizeCheck(remaining)
                return
            }
        }
        closeNote()
        clearSwipe()
        invalidateWarm()
        const place = { chapter: state.chapter, offset: state.location.offset, snippet: state.location.snippet }
        applyLayout()
        fitBlocks(chapterDocument(), state.geometry)
        measure()
        await show(place, false)
    }

    // --- Listening ---------------------------------------------------------------

    // What can be read aloud from a chapter document, block by block, in
    // the text model's offsets: each paragraph's text, the spans not to say
    // (note markers), and what kind of block it is.
    const sceneBreak = /^\s*(?:[*⁂※✻❦•·~#]\s*){1,7}$/

    function blocksOf(doc) {
        const index = buildIndex(doc)
        const blocks = []
        const blockSelector = 'p, h1, h2, h3, h4, h5, h6, li, blockquote, dd, dt, figcaption, td, th, pre, div, section, article, aside, body'
        let current = null
        for (const entry of index.nodes) {
            const parent = entry.node.parentElement
            const block = parent ? parent.closest(blockSelector) : null
            if (!current || current.element !== block) {
                current = { element: block, start: entry.start, end: entry.start, skips: [] }
                blocks.push(current)
            }
            current.end = entry.start + entry.length
            // Note references and their markers are seen, not heard.
            const anchor = parent && parent.closest('a')
            const marker = parent && parent.closest('sup, sub')
            if ((anchor && hrefOf(anchor) && isNoteReference(anchor)) ||
                (marker && /^[\s\d*†‡§¶#a-z.,]*$/i.test(entry.node.data)))
                current.skips.push([entry.start, entry.start + entry.length])
        }
        const result = []
        for (const block of blocks) {
            const text = index.text.slice(block.start, block.end)
            if (!text.trim())
                continue
            const tag = block.element ? block.element.localName : ''
            const kind = sceneBreak.test(text) ? 'break' : /^h[1-6]$/.test(tag) ? 'heading' : 'text'
            result.push({ start: block.start, end: block.end, text, skips: block.skips, kind })
        }
        return result
    }

    // The visible chapter's blocks, or another chapter's, parsed aside
    // without showing it.
    async function blocksOfChapter(chapter) {
        if (chapter === state.chapter && state.index)
            return blocksOf(chapterDocument())
        const url = new URL(state.book.base + state.book.spine[chapter].href)
        const doc = await documentAt(url, chapter)
        return blocksOf(doc)
    }

    async function applyChapterDelta(delta) {
        if (!state.book || delta === 0)
            return
        if (delta > 0) {
            let target = state.chapter
            for (let i = 0; i < delta; ++i) {
                const next = linearAfter(target)
                if (next < 0)
                    break
                target = next
            }
            if (target >= 0 && target !== state.chapter) {
                emitPageTurn(1)
                await show({ chapter: target, offset: 0 }, true, 1)
            }
            return
        }
        let steps = -delta
        let target = state.chapter
        let moved = false
        if (state.page > 0) {
            moved = true
            --steps
        }
        for (let i = 0; i < steps; ++i) {
            const prev = linearBefore(target)
            if (prev < 0)
                break
            target = prev
            moved = true
        }
        if (moved && target >= 0) {
            emitPageTurn(-1)
            await show({ chapter: target, offset: 0 }, true, -1)
        }
    }

    async function applySpeakInQueue(start, end, follow) {
        api.highlight('cb-spoken', start > 0 ? [{ start: 0, end: start }] : [])
        api.highlight('cb-speaking', [{ start, end }])
        if (!follow)
            return
        const page = pageOfOffset(start)
        if (page !== state.page) {
            await turnTo(page, true)
            report(true)
        }
    }

    // --- The window's interface ------------------------------------------------

    const api = {
        open(book, position, style) {
            ++state.loadGen
            ++state.speakGen
            ++state.foundGen
            state.pendingChapterDelta = 0
            bumpFrameGen(activeFrameEl)
            bumpFrameGen(standbyFrameEl)
            cancelAllFrameLoads()
            cancelAnimation()
            invalidateWarm()
            return run(async () => {
                cancelAnimation()
                invalidateWarm()
                clearMarginNotes()
                closeNote()
                hideFromHere(0)
                activeFrameEl = document.getElementById('book')
                standbyFrameEl = document.getElementById('book-back')
                bumpFrameGen(activeFrameEl)
                bumpFrameGen(standbyFrameEl)
                if (standbyFrameEl) {
                    hideFrameImmediately(standbyFrameEl)
                    standbyFrameEl.onload = null
                    standbyFrameEl.onerror = null
                    standbyFrameEl.src = 'about:blank'
                }
                state.book = book
                state.style = style
                state.rtl = !!(book && book.rtl)
                state.vertical = ''
                state.history = []
                state.forward = []
                state.justJumped = false
                state.prefetched = new Set()
                state.hyphenatedNodes = new Map()
                state.chapter = -1
                state.stageWidth = 0
                state.stageHeight = 0
                state.nudgeGuardUntil = 0
                state.lastTurnAt = 0
                clearTimeout(resizeTimer)
                resizeTimer = 0
                state.index = null
                state.location = null
                state.decorated = -1
                state.decorations = {}
                state.marks = []
                applyPageColors()
                await show({ chapter: position.chapter || 0, offset: position.offset || 0, snippet: position.snippet || '' }, false, 0)
            })
        },

        close() {
            ++state.loadGen
            ++state.speakGen
            ++state.foundGen
            state.pendingChapterDelta = 0
            bumpFrameGen(activeFrameEl)
            bumpFrameGen(standbyFrameEl)
            cancelAllFrameLoads()
            cancelAnimation()
            invalidateWarm()
            return run(async () => {
                cancelAnimation()
                invalidateWarm()
                clearMarginNotes()
                closeNote()
                hideFromHere(0)
                clearTimeout(selectionTimer)
                ++refreshGen
                clearRefreshStyles()
                state.book = null
                state.rtl = false
                state.vertical = ''
                state.chapter = -1
                state.stageWidth = 0
                state.stageHeight = 0
                state.nudgeGuardUntil = 0
                state.lastTurnAt = 0
                clearTimeout(resizeTimer)
                resizeTimer = 0
                state.index = null
                state.location = null
                state.decorated = -1
                state.decorations = {}
                state.marks = []
                state.history = []
                state.forward = []
                state.justJumped = false
                state.prefetched = new Set()
                state.hyphenatedNodes = new Map()
                for (const f of [frame(), standby()]) {
                    if (!f)
                        continue
                    bumpFrameGen(f)
                    hideFrameImmediately(f)
                    f.onload = null
                    f.onerror = null
                    f.src = 'about:blank'
                }
                activeFrameEl = document.getElementById('book')
                standbyFrameEl = document.getElementById('book-back')
            })
        },

        setStyle(style) {
            clearSwipe()
            return run(async () => {
                const prev = state.style
                state.style = style
                applyPageColors()
                invalidateWarm()
                if (!state.index || !state.location)
                    return
                const doc = chapterDocument()
                const layoutKeys = ['font', 'fontScale', 'fontWeight', 'lineHeight', 'paragraphSpacing',
                                    'margin', 'measure', 'justify', 'hyphenate', 'layout', 'publisher',
                                    'marginTop', 'marginBottom', 'dropCap', 'singleColumn']
                const layoutChanged = !prev || layoutKeys.some(k => prev[k] !== style[k])
                if (layoutChanged && (!prev || prev.dropCap !== style.dropCap || prev.publisher !== style.publisher))
                    markDropCap(doc)
                if (!layoutChanged) {
                    applyTypography(doc)
                    classifyImages(doc)
                    scheduleWarm(1, 200)
                    return
                }
                const place = { chapter: state.chapter, offset: state.location.offset, snippet: state.location.snippet }
                const wantHyphen = !style.publisher && style.justify && style.hyphenate
                if (wantHyphen && !state.hyphenation) {
                    state.hyphenation = await Hyphenation.load(effectiveChapterLanguage(doc))
                    if (state.hyphenation) {
                        hyphenate(doc)
                        state.index = buildIndex(doc)
                        restoreDecorations()
                    }
                } else if (!wantHyphen && state.hyphenation) {
                    unhyphenate()
                    state.hyphenation = false
                    state.index = buildIndex(doc)
                    restoreDecorations()
                }
                if (!prev || prev.publisher !== style.publisher) {
                    if (doc.documentElement && doc.documentElement.removeAttribute)
                        doc.documentElement.removeAttribute('data-cb-nowrap-checked')
                }
                applyTypography(doc)
                classifyImages(doc)
                if (!prev || prev.font !== style.font || prev.publisher !== style.publisher) {
                    try { await doc.fonts.ready } catch (e) { }
                }
                applyLayout()
                clearTimeout(resizeTimer)
                resizeTimer = 0
                fitBlocks(doc, state.geometry)
                measure()
                const page = pageOfOffset(resolveOffset(place.offset, place.snippet))
                await turnTo(page, false)
                report()
                scheduleWarm(1, 200)
            })
        },

        next() {
            state.pendingChapterDelta = 0
            cancelAnimation(!!state.index && state.page < state.pages - 1)
            return run(async () => {
                if (!state.index)
                    return
                if (state.page < state.pages - 1 && canScrollToPage(state.page + 1)) {
                    emitPageTurn(1)
                    const settled = await turnTo(state.page + 1, true)
                    if (settled) {
                        report()
                        scheduleWarm(1)
                    }
                    return
                }
                const chapter = linearAfter(state.chapter)
                if (chapter < 0) {
                    report()
                    return
                }
                emitPageTurn(1)
                await show({ chapter, offset: 0 }, true, 1)
            })
        },

        prev() {
            state.pendingChapterDelta = 0
            cancelAnimation(!!state.index && state.page > 0)
            return run(async () => {
                if (!state.index)
                    return
                if (state.page > 0 && canScrollToPage(state.page - 1)) {
                    emitPageTurn(-1)
                    const settled = await turnTo(state.page - 1, true)
                    if (settled) {
                        report()
                        scheduleWarm(-1)
                    }
                    return
                }
                const chapter = linearBefore(state.chapter)
                if (chapter >= 0) {
                    emitPageTurn(-1)
                    await show({ chapter, end: true }, true, -1)
                }
            })
        },

        nextChapter() {
            cancelAnimation(false)
            state.pendingChapterDelta += 1
            if (state.chapterDrainQueued)
                return state.queue
            state.chapterDrainQueued = true
            return run(async () => {
                const delta = state.pendingChapterDelta
                state.pendingChapterDelta = 0
                state.chapterDrainQueued = false
                if (delta !== 0)
                    await applyChapterDelta(delta)
            })
        },

        prevChapter() {
            cancelAnimation(false)
            state.pendingChapterDelta -= 1
            if (state.chapterDrainQueued)
                return state.queue
            state.chapterDrainQueued = true
            return run(async () => {
                const delta = state.pendingChapterDelta
                state.pendingChapterDelta = 0
                state.chapterDrainQueued = false
                if (delta !== 0)
                    await applyChapterDelta(delta)
            })
        },

        goTo(place) {
            state.pendingChapterDelta = 0
            cancelAnimation(false)
            return run(async () => {
                if (!place.quiet)
                    remember()
                await show(place, !place.instant, 0)
            })
        },

        goToAndSpeak(target, chapter, start, end, follow, expectedSession) {
            state.pendingChapterDelta = 0
            const gen = state.loadGen
            const sGen = ++state.speakGen
            const sid = (expectedSession !== undefined && expectedSession !== null && Number(expectedSession) > 0)
                ? Number(expectedSession) : sessionId()
            const wantedChapter = (chapter !== undefined && chapter !== null)
                ? Number(chapter) : (target && target.chapter !== undefined ? Number(target.chapter) : -1)
            cancelAnimation(false)
            return run(async () => {
                if (gen !== state.loadGen || sGen !== state.speakGen || !state.book || (sid && sessionId() !== sid))
                    return false
                if (target && !target.quiet)
                    remember()
                await show(target, !(target && target.instant), 0)
                if (gen !== state.loadGen || sGen !== state.speakGen || !state.index || !state.book
                    || (sid && sessionId() !== sid))
                    return false
                if (wantedChapter >= 0 && state.chapter !== wantedChapter)
                    return false
                await applySpeakInQueue(start, end, !!follow)
                return true
            })
        },

        goToAndFound(target, hits, current, expectedSession) {
            state.pendingChapterDelta = 0
            const gen = state.loadGen
            const fGen = ++state.foundGen
            const sid = (expectedSession !== undefined && expectedSession !== null && Number(expectedSession) > 0)
                ? Number(expectedSession) : sessionId()
            const wantedChapter = target && target.chapter !== undefined ? Number(target.chapter) : -1
            cancelAnimation(false)
            return run(async () => {
                if (gen !== state.loadGen || fGen !== state.foundGen || !state.book || (sid && sessionId() !== sid))
                    return false
                if (target && !target.quiet)
                    remember()
                await show(target, !(target && target.instant), 0)
                if (gen !== state.loadGen || fGen !== state.foundGen || !state.index || !state.book
                    || (sid && sessionId() !== sid))
                    return false
                if (wantedChapter >= 0 && state.chapter !== wantedChapter)
                    return false
                api.found(hits, current)
                return true
            })
        },

        back() {
            state.pendingChapterDelta = 0
            cancelAnimation(false)
            return run(async () => {
                const place = state.history.pop()
                if (!place)
                    return
                const current = snapshotLocation()
                if (current) {
                    state.forward.push(current)
                    if (state.forward.length > 50)
                        state.forward.shift()
                }
                state.justJumped = false
                await show(place, true, 0)
            })
        },

        forward() {
            state.pendingChapterDelta = 0
            cancelAnimation(false)
            return run(async () => {
                const place = state.forward.pop()
                if (!place)
                    return
                const current = snapshotLocation()
                if (current) {
                    state.history.push(current)
                    if (state.history.length > 50)
                        state.history.shift()
                }
                state.justJumped = false
                await show(place, true, 0)
            })
        },

        canGoBack() { return state.history.length > 0 },
        canGoForward() { return state.forward.length > 0 },

        // Closes the note pop-over or the selection; false when there was
        // nothing to close, so the window can go back to the library.
        escape() {
            if (closeNote())
                return true
            const selection = state.index ? chapterDocument().getSelection() : null
            if (selection && !selection.isCollapsed) {
                selection.removeAllRanges()
                return true
            }
            return false
        },

        location() { return state.location },

        // What the surface is showing, for tests.
        debug() {
            const f = frame()
            return JSON.stringify({
                chapter: state.chapter, page: state.page, pages: state.pages, bridge: !!state.bridge,
                book: !!state.book, geometry: state.geometry, src: f.src, shown: f.classList.contains('shown'),
                indexed: state.index ? state.index.length : -1, location: state.location,
            })
        },

        // Marks spans of the chapter's text: [{start, end}] under a name
        // styled in the typography (cb-search, cb-speaking).
        highlight(name, spans) {
            // Kept, so the chapter laid out again (a new size, hyphens) gets
            // its highlights back.
            if (state.decorated !== state.chapter) {
                state.decorations = {}
                state.decorated = state.chapter
            }
            state.decorations[name] = spans || []
            const view = frame().contentWindow
            if (!state.index || !view || !view.CSS || !view.CSS.highlights)
                return
            const ranges = (spans || []).map(span => rangeFor(span.start, span.end)).filter(Boolean)
            if (ranges.length) {
                const highlight = new view.Highlight(...ranges)
                // Priority order: spoken dimming < user marks < active sentence < search < current match.
                highlight.priority = name === 'cb-found' ? 4
                    : name === 'cb-search' ? 3
                    : name === 'cb-speaking' ? 2
                    : name === 'cb-spoken' ? 0 : 1
                view.CSS.highlights.set(name, highlight)
            } else {
                view.CSS.highlights.delete(name)
            }
            if (name === 'cb-speaking' && !(spans && spans.length)) {
                ++state.speakGen
                api.highlight('cb-spoken', [])
            }
        },

        // The chapter's highlights, each in its color; those with notes are
        // underlined too. A click on one is reported, not taken as a turn.
        marks(spans) {
            state.marks = spans || []
            for (const color of ['yellow', 'green', 'blue', 'pink'])
                api.highlight('cb-mark-' + color, state.marks.filter(span => span.color === color))
            api.highlight('cb-noted', state.marks.filter(span => span.noted))
            scheduleMarginNotes()
        },

        clearSelection() {
            const selection = state.index ? chapterDocument().getSelection() : null
            if (selection)
                selection.removeAllRanges()
        },

        // Search hits in the chapter shown, and the one gone to.
        found(spans, current) {
            ++state.foundGen
            api.highlight('cb-search', spans)
            api.highlight('cb-found', current ? [current] : [])
        },

        // The blocks to read aloud from a chapter, reported to the bridge
        // when they're ready (the window can't wait on a promise).
        requestSpeakable(chapter) {
            const sid = sessionId()
            const wanted = chapter === undefined || chapter === null || chapter < 0 ? state.chapter : chapter
            const deliver = blocks => {
                if (sid !== sessionId() || !state.bridge || !state.bridge.speakableReadyFor)
                    return
                state.bridge.speakableReadyFor(sid, wanted, blocks)
            }
            blocksOfChapter(wanted)
                .then(blocks => deliver(JSON.stringify(blocks)))
                .catch(error => {
                    log(error && error.stack || error)
                    deliver('[]')
                })
        },

        // The offset the narration should start from: the top of this page.
        listeningStart() {
            return state.location ? { chapter: state.location.chapter, offset: state.location.offset } : null
        },

        // The sentence being spoken: serialized through state.queue whenever
        // navigation is active or page-following is requested, verifying active
        // session and target chapter before highlighting or turning.
        speak(start, end, follow, chapter, expectedSession) {
            const gen = state.loadGen
            const sGen = ++state.speakGen
            const sid = (expectedSession !== undefined && expectedSession !== null && Number(expectedSession) > 0)
                ? Number(expectedSession) : sessionId()
            const targetChapter = (chapter !== undefined && chapter !== null) ? Number(chapter) : null
            if (state.navBusy === 0 && !follow) {
                if (!state.index || !state.book)
                    return Promise.resolve(false)
                if (sid && sessionId() !== sid)
                    return Promise.resolve(false)
                if (targetChapter !== null && state.chapter !== targetChapter)
                    return Promise.resolve(false)
                api.highlight('cb-spoken', start > 0 ? [{ start: 0, end: start }] : [])
                api.highlight('cb-speaking', [{ start, end }])
                return Promise.resolve(true)
            }
            return run(async () => {
                if (gen !== state.loadGen || sGen !== state.speakGen || !state.index || !state.book)
                    return false
                if (sid && sessionId() !== sid)
                    return false
                if (targetChapter !== null && state.chapter !== targetChapter)
                    return false
                await applySpeakInQueue(start, end, !!follow)
                return true
            })
        },

        // A few sentences from the page in view: how a voice would read
        // this book. A paragraph that begins on the page is preferred to one
        // carried over from the page before.
        sampleText() {
            if (!state.index)
                return ''
            const blocks = blocksOf(chapterDocument()).filter(b => b.kind === 'text' && b.text.trim().length > 60)
            const from = state.location ? state.location.offset : 0
            const block = blocks.find(b => b.start >= from) || blocks.find(b => b.end > from) || blocks[0]
            if (!block)
                return ''
            let text = ''
            for (let i = 0; i < block.text.length; ++i) {
                const at = block.start + i
                if (!block.skips.some(([start, end]) => at >= start && at < end))
                    text += block.text[i]
            }
            text = text.replace(/\s+/g, ' ').trim()
            if (text.length <= 320)
                return text
            let end = -1
            for (const match of text.matchAll(/[.!?\u2026]['"\u2019\u201d)\]]*(?=\s)/g)) {
                const stop = match.index + match[0].length
                if (stop > 320)
                    break
                end = stop
            }
            return end > 60 ? text.slice(0, end) : text.slice(0, text.lastIndexOf(' ', 320)) + '\u2026'
        },

        placeAt(x, y) { return placeAt(x, y) },

        // Guards ResizeObserver/relayout against the transient 1 px surface
        // recovery nudge from EpubReader.qml so returning from a workspace
        // never reflows text lines, while genuine window resizes still relayout.
        beginSurfaceNudge(maxMs = 1000) {
            const parsed = Number(maxMs)
            const duration = Number.isFinite(parsed) ? clamp(parsed, 100, 3000) : 1000
            const now = performance.now()
            state.nudgeGuardUntil = Math.max(state.nudgeGuardUntil, now + duration)
            const s = stage()
            if (resizeTimer && s && isNudgeDelta(s.clientWidth, s.clientHeight)) {
                const remaining = Math.max(120, Math.ceil(state.nudgeGuardUntil - now) + 20)
                scheduleResizeCheck(remaining)
            }
            return true
        },

        endSurfaceNudge(settleMs = 450) {
            const parsed = Number(settleMs)
            const settle = Number.isFinite(parsed) ? clamp(parsed, 0, 2000) : 450
            const now = performance.now()
            const target = now + settle
            state.nudgeGuardUntil = state.nudgeGuardUntil > now ? Math.min(state.nudgeGuardUntil, target) : target
            const s = stage()
            if (s && state.stageWidth > 0 && state.stageHeight > 0) {
                const w = s.clientWidth, h = s.clientHeight
                if (w === state.stageWidth && h === state.stageHeight) {
                    clearTimeout(resizeTimer)
                    resizeTimer = 0
                } else if (resizeTimer && isNudgeDelta(w, h)) {
                    const remaining = Math.max(20, Math.ceil(state.nudgeGuardUntil - now) + 20)
                    scheduleResizeCheck(remaining)
                }
            }
            return true
        },

        // The window is back in view: force Blink and cc's damage tracker to
        // submit a real CompositorFrame (a transparent outline is elided as
        // zero-damage) using a 1x1 corner sentinel inside the outer reading
        // margin. Never toggles opacity or transform on the page or chapter
        // iframe, keeping subpixel glyph rendering and line positions locked.
        refresh() {
            const gen = ++refreshGen
            clearTimeout(refreshCleanupTimer)
            const probe = paintProbeElement()
            if (probe) {
                refreshParity = !refreshParity
                probe.style.backgroundColor = refreshParity
                    ? 'rgba(0, 0, 0, 0.008)'
                    : 'rgba(255, 255, 255, 0.008)'
            }
            const restore = () => {
                if (gen !== refreshGen)
                    return
                clearRefreshStyles()
            }
            requestAnimationFrame(() => requestAnimationFrame(restore))
            refreshCleanupTimer = setTimeout(restore, 120)
            return true
        },

        // The selected text, for copying from the window.
        selectedText() {
            const selection = state.index ? chapterDocument().getSelection() : null
            return selection ? selection.toString().split(SHY).join('') : ''
        },
    }

    function applyPageColors() {
        const t = state.style.theme
        const root = document.documentElement.style
        const r = state.style.radius || 0
        root.setProperty('--cb-bg', t.bg)
        root.setProperty('--cb-fg', t.fg)
        root.setProperty('--cb-ink-soft', t.inkSoft || t.fg)
        root.setProperty('--cb-link', t.accentInk || t.link)
        root.setProperty('--cb-muted', t.muted)
        root.setProperty('--cb-popover', t.popover)
        root.setProperty('--cb-highlight', t.highlight || t.markYellow || '#F7DE8A')
        root.setProperty('--cb-border', t.border)
        root.setProperty('--cb-radius', (r > 0 ? Math.min(7, r) : 0) + 'px')
        root.setProperty('--cb-radius-lg', (r > 0 ? Math.min(12, r) : 0) + 'px')
        root.setProperty('--cb-radius-sm', (r > 0 ? Math.min(6, r) : 0) + 'px')
        document.documentElement.style.colorScheme = t.dark ? 'dark' : 'light'
    }

    document.addEventListener('DOMContentLoaded', () => {
        new ResizeObserver(onResize).observe(stage())
        document.addEventListener('wheel', onWheel, { passive: false })
        document.addEventListener('keydown', onKey, true)
        stage().addEventListener('click', event => {
            if (event.target !== stage() || event.detail > 1)
                return
            if (state.note) {
                closeNote()
                return
            }
            tap()
        })
        new QWebChannel(qt.webChannelTransport, channel => {
            state.bridge = channel.objects.bridge
            state.bridge.surfaceLoaded()
        })
    })

    return api
})()
