// RTL's waitFor/findBy timeout window is scaled up proportionally to CPU
// oversubscription (measured on a shared machine with the full 13-worker jest
// suite plus external load: fixed 1s/5s windows produced false reds for tests
// with correct assertions on a slow machine; the same load with --runInBand
// passed fully, so it is pure timing, not a logic regression). Formula, cap,
// and rationale are in @/testSupport/rtlWindow; idle machines and CI runners
// have a factor of 1, so behavior matches a fixed 5s exactly.
//
// This must run in setupFilesAfterEnv (not setupFiles): on first import RTL
// uses `typeof afterEach === 'function'` to decide whether to register auto
// cleanup; in setupFiles the test framework is not installed yet and
// afterEach does not exist, so importing there disables auto cleanup and
// modals accumulate across tests, polluting document.body.
if (typeof window !== 'undefined') {
  const { configure } = require('@testing-library/react');
  const { RTL_ASYNC_UTIL_TIMEOUT } = require('@/testSupport/rtlWindow');
  configure({ asyncUtilTimeout: RTL_ASYNC_UTIL_TIMEOUT });
}
