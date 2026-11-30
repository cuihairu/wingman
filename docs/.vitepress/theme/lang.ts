// First-visit automatic language selection, single point for the whole site (fleet layout: root = English home, Chinese mirror at /zh/).
// Priority: manual localStorage pick > navigator.language > keep the current locale.
// Lives in the theme layer rather than per-page <script setup>: the redirect decision only matters on the root page, but the
// click bookkeeping (clicking English on a /zh/ page to go back to English) is needed on both sides — splitting it into
// two per-page scripts would drift apart; the 2026-10-18 zh-page script that "sat mounted but never took effect" went stale exactly that way.
const KEY = 'wingman-lang-auto-picked'
const BASE = '/wingman/' // same value as base in config.mts; client code cannot import the mts, so hardcode per the legacy-script convention
const ROOT_PATH = BASE
const ZH_PATH = BASE + 'zh/'

export function setupLangPick(): void {
  if (typeof window === 'undefined') return
  const p = window.location.pathname
  if (p === ROOT_PATH || p === ROOT_PATH.slice(0, -1)) {
    const picked = localStorage.getItem(KEY)
    if (picked === ZH_PATH || picked === ROOT_PATH) {
      // Manual pick wins: only redirect when the landing spot disagrees with the pick
      if (picked !== p) window.location.replace(picked)
    } else {
      // Stale pre-fix values (e.g. the long-gone index.en.html) get cleared outright, falling through to auto detection
      if (picked !== null) localStorage.removeItem(KEY)
      const langs = (navigator.languages?.length ? navigator.languages : [navigator.language]).map((l) =>
        l.toLowerCase()
      )
      if (langs.some((l) => l.startsWith('zh'))) window.location.replace(ZH_PATH)
    }
  }
  window.addEventListener(
    'click',
    (e) => {
      const a = (e.target as HTMLElement)?.closest?.('a') as HTMLAnchorElement | null
      const href = a?.getAttribute('href') || ''
      // Both shapes accepted: in-site links after build are /wingman/zh/…, in md sources they are relative zh/…
      if (href.startsWith(ZH_PATH) || href.startsWith('zh/')) localStorage.setItem(KEY, ZH_PATH)
      else if (href === ROOT_PATH || href === ROOT_PATH.slice(0, -1)) localStorage.setItem(KEY, ROOT_PATH)
    },
    true
  )
}
