// https://umijs.org/config/
import { defineConfig } from '@umijs/max';
import { join } from 'path';
import defaultSettings from './defaultSettings';
import proxy from './proxy';
import routes from './routes';

const { REACT_APP_ENV = 'dev' } = process.env;

export default defineConfig({
  /**
   * @name enable hash mode
   * @description Add a hash suffix to build artifacts. Typically used for incremental releases and to avoid stale browser caches.
   * @doc https://umijs.org/docs/api/config#hash
   */
  hash: true,

  /**
   * @name compatibility settings
   * @description IE11 support is not guaranteed; check every dependency you use
   * @doc https://umijs.org/docs/api/config#targets
   */
  // targets: {
  //   ie: 11,
  // },
  /**
   * @name routes config; files not referenced by a route are not compiled
   * @description Only path, component, routes, redirect, wrappers and title are supported
   * @doc https://umijs.org/docs/guides/routes
   */
  // umi routes: https://umijs.org/docs/routing
  routes,
  /**
   * @name theme config
   * @description Called "theme", but it only sets less variables
   * @doc antd theme config https://ant.design/docs/react/customize-theme-cn
   * @doc umi theme config https://umijs.org/docs/api/config#theme
   */
  theme: {
    // Set this to 'default' if you don't want dynamic theming via ConfigProvider
    // Only 'variable' allows ConfigProvider to set the primary color dynamically
    'root-entry-name': 'variable',
  },
  /**
   * @name moment i18n config
   * @description If you don't need internationalization, enabling this reduces the JS bundle size
   * @doc https://umijs.org/docs/api/config#ignoremomentlocale
   */
  ignoreMomentLocale: true,
  /**
   * @name proxy config
   * @description Lets your local server proxy to your remote server so you can access its data
   * @see Note: proxies only work during local development, not after a build.
   * @doc proxy introduction https://umijs.org/docs/guides/proxy
   * @doc proxy config https://umijs.org/docs/api/config#proxy
   */
  proxy: proxy[REACT_APP_ENV as keyof typeof proxy],
  /**
   * @name fast refresh config
   * @description A neat hot-reload component that preserves state across updates
   */
  fastRefresh: true,
  //============== The rest are Umi Max plugin configs ===============
  /**
   * @name data flow plugin
   * @@doc https://umijs.org/docs/max/data-flow
   */
  model: {},
  /**
   * A global initial data stream that can be shared across plugins
   * @description Can hold global data such as user info or shared state; the initial state is created at the very start of the Umi app.
   * @doc https://umijs.org/docs/max/data-flow#%E5%85%A8%E5%B1%80%E5%88%9D%E5%A7%8B%E7%8A%B6%E6%80%81
   */
  initialState: {},
  /**
   * @name layout plugin
   * @doc https://umijs.org/docs/max/layout-menu
   */
  title: 'Wingman',
  layout: {
    locale: true,
    ...defaultSettings,
  },
  // Use product logo as favicon
  favicons: ['/logo.png'],
  /**
   * @name moment2dayjs plugin
   * @description Replace moment with dayjs throughout the project
   * @doc https://umijs.org/docs/max/moment2dayjs
   */
  moment2dayjs: {
    preset: 'antd',
    plugins: ['duration'],
  },
  /**
   * @name i18n plugin
   * @doc https://umijs.org/docs/max/i18n
   */
  locale: {
    // default zh-CN
    default: 'zh-CN',
    antd: true,
    // default true, when it is true, will use `navigator.language` overwrite default
    baseNavigator: true,
  },
  /**
   * @name antd plugin
   * @description Includes the babel import plugin
   * @doc https://umijs.org/docs/max/antd#antd
   */
  antd: {},
  /**
   * @name network request config
   * @description Provides a unified approach to requests and error handling, built on axios and ahooks' useRequest.
   * @doc https://umijs.org/docs/max/request
   */
  request: {},
  /**
   * @name access plugin
   * @description Access-control plugin based on initialState; initialState must be enabled first
   * @doc https://umijs.org/docs/max/access
   */
  access: {},
  /**
   * @name extra scripts in <head>
   * @description Configures extra scripts in <head>
   */
  headScripts: [
    // Avoids the blank screen on first load
    { src: '/scripts/loading.js', async: true },
  ],
  mfsu: {
    strategy: 'normal',
  },
  esbuildMinifyIIFE: true,
  // Monaco editor: enable by default when dependency exists; fallback to shim if
  // not installed or explicitly disabled via DISABLE_MONACO=1.
  alias: ((): Record<string, string> => {
    const disable = process.env.DISABLE_MONACO === '1' || process.env.DISABLE_MONACO === 'true';
    if (disable) {
      return { '@monaco-editor/react': join(__dirname, '../src/shims/monacoReactShim') };
    }
    try {
      // If real package is installed, use it by default
      require.resolve('@monaco-editor/react');
      return {};
    } catch {
      // Auto-fallback without breaking build
      return { '@monaco-editor/react': join(__dirname, '../src/shims/monacoReactShim') };
    }
  })(),
});
