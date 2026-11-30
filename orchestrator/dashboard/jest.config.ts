import os from 'os';

// Unit-test budget = 3 x the RTL async wait window (multiple waitFor calls in a
// test plus allowance for in-component backoff), with a 15s floor / 180s cap:
// at factor 1 (idle/CI) this matches a fixed 15s exactly. The window formula and
// its empirical basis are in ./src/testSupport/rtlWindow -- the same formula is
// inlined here (jest.config.ts is loaded by jest as native ESM, so it cannot
// share a module via moduleNameMapper or extensionless imports)
const STARVATION_FACTOR = Math.max(1, Math.ceil(os.loadavg()[0] / Math.max(1, os.cpus().length)));
const RTL_ASYNC_UTIL_TIMEOUT = Math.min(5000 * STARVATION_FACTOR, 60000);
const TEST_TIMEOUT_MS = Math.min(Math.max(15000, RTL_ASYNC_UTIL_TIMEOUT * 3), 180000);

export default async () => {
  return {
    rootDir: '.',
    testEnvironment: 'jsdom',
    testMatch: ['**/?(*.)+(spec|test).[jt]s?(x)'],
    transform: {
      '^.+\\.(t|j)sx?$': [
        'ts-jest',
        {
          tsconfig: '<rootDir>/tsconfig.jest.json',
        },
      ],
    },
    moduleNameMapper: {
      '^@/(.*)$': '<rootDir>/src/$1',
      '\\.(css|less|scss|sass)$': '<rootDir>/tests/mocks/styleMock.js',
    },
    testEnvironmentOptions: {
      url: 'http://localhost:8000',
    },
    setupFiles: ['./tests/setupTests.jsx'],
    // setupRTL must be in this array (framework installed, RTL auto-cleanup
    // registered properly): see the header comment in tests/setupRTL.jsx
    setupFilesAfterEnv: ['@testing-library/jest-dom', './tests/setupRTL.jsx'],
    // Unit-test budget: see the TEST_TIMEOUT_MS comment at the top of the file
    // (scales with the CPU oversubscription factor; 15s on idle/CI, matching the
    // historical baseline)
    testTimeout: TEST_TIMEOUT_MS,
    globals: {
      localStorage: null,
    },
    // Coverage gate: with --coverage, any metric below its threshold fails the run
    coverageThreshold: {
      global: {
        statements: 95,
        branches: 95,
        functions: 95,
        lines: 95,
      },
    },
  };
};
