/**
 * @name Umi route config
 * @description Wingman game automation control engine - route config
 * @doc https://umijs.org/docs/guides/routes
 */
export default [
  // User login
  {
    path: '/user',
    layout: false,
    routes: [
      {
        name: 'login',
        path: '/user/login',
        component: './User/Login',
      },
    ],
  },
  // Home page
  {
    path: '/',
    component: './Welcome',
  },
  // Agent management
  {
    path: '/agents',
    name: 'Agents',
    icon: 'api',
    component: './Agents',
  },
  // Team collaboration (multi-agent teams and team inbox push)
  {
    path: '/teams',
    name: 'Teams',
    icon: 'team',
    component: './Teams',
    access: 'canAgentManage',
  },
  // Workflow management
  {
    path: '/workflows',
    name: 'Workflows',
    icon: 'block',
    component: './Workflows',
  },
  // Execution records (ADR: Execution as the Platform Core Object)
  {
    path: '/executions',
    name: 'Executions',
    icon: 'history',
    component: './Executions',
  },
  // Script management
  {
    path: '/scripts',
    name: 'Scripts',
    icon: 'file',
    component: './Scripts',
  },
  // Game monitoring
  {
    path: '/monitor',
    name: 'Monitor',
    icon: 'desktop',
    component: './Monitor',
  },
  // User center
  {
    path: '/account',
    name: 'Account',
    icon: 'user',
    routes: [
      {
        path: '/account',
        redirect: '/account/center',
      },
      {
        path: '/account/center',
        name: 'Profile',
        component: './Profile',
      },
      {
        path: '/account/messages',
        name: 'Messages',
        component: './Account/Messages',
      },
    ],
  },
  // Support feedback
  {
    path: '/support/feedback',
    name: 'Feedback',
    icon: 'message',
    component: './Support/Feedback',
  },
  // Settings
  {
    path: '/settings',
    name: 'Settings',
    icon: 'setting',
    component: './Settings',
  },
  // Admin audit
  {
    path: '/admin',
    name: 'Admin',
    icon: 'shield',
    access: 'canAccessAdmin',
    routes: [
      {
        path: '/admin',
        redirect: '/admin/users',
      },
      {
        path: '/admin/users',
        name: 'Users',
        icon: 'user',
        component: './Admin/Users',
        access: 'canUserManage',
      },
      {
        path: '/admin/roles',
        name: 'Roles',
        icon: 'team',
        component: './Admin/Roles',
        access: 'canRoleManage',
      },
      {
        path: '/admin/login-logs',
        name: 'Login Logs',
        icon: 'security',
        component: './Admin/LoginLogs',
        access: 'canAccessAdmin',
      },
      {
        path: '/admin/operation-logs',
        name: 'Operation Logs',
        icon: 'audit',
        component: './Admin/OperationLogs',
        access: 'canAccessAdmin',
      },
      {
        path: '/admin/agent-tokens',
        name: 'Agent Tokens',
        icon: 'key',
        component: './Admin/AgentTokens',
        access: 'canAgentTokenManage',
      },
    ],
  },
  // Error pages
  {
    path: '/403',
    layout: false,
    component: './403',
  },
  {
    path: '/404',
    layout: false,
    component: './404',
  },
  {
    path: '*',
    redirect: '/404',
  },
];
