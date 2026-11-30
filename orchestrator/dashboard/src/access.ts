/**
 * @see https://umijs.org/docs/max/access#access
 * Wingman simplified access control
 * */
type AccessCurrentUser = {
  access?: string;
};

export default function access(initialState: { currentUser?: AccessCurrentUser } | undefined) {
  const acc = ((initialState?.currentUser as any)?.access as string | undefined) || '';
  const perms = new Set(
    acc
      .split(',')
      .map((token) => token.trim().toLowerCase())
      .filter(Boolean),
  );
  const has = (p: string) => {
    const key = (p || '').toLowerCase();
    return perms.has('*') || perms.has(key);
  };
  return {
    canAdmin: has('admin'),
    canAgentManage: has('agents:manage') || has('admin'),
    canUserManage: has('users:manage') || has('admin'),
    canRoleManage: has('roles:manage') || has('admin'),
    // Registration token management (A3-P2; agenttokens:manage is not granted to
    // built-in roles, so only admin by default)
    canAgentTokenManage: has('agenttokens:manage') || has('admin'),
    // Bulk run/stop scripts uses the same permission code as single-agent run
    canScriptRun: has('scripts:run') || has('admin'),
    // Remote desktop (Guacamole pixel surface): view = watch + recording search;
    // control = take over + delete recordings
    canDesktopView: has('desktop:view') || has('admin'),
    canDesktopControl: has('desktop:control') || has('admin'),
    // Any admin-area permission shows the Admin menu; each subpage is guarded by its own access check
    canAccessAdmin: has('admin') || has('users:manage') || has('roles:manage'),
  };
}
