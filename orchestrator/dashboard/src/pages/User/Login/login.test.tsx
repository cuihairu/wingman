import { render, fireEvent, act, waitFor } from '@testing-library/react';
import React from 'react';
import { BRAND } from '@/config/branding';
import { history } from '@umijs/max';
import Login from './index';

describe('Login Page', () => {
  it('should show login form', async () => {
    const rootContainer = render(<Login />);

    await rootContainer.findAllByText(BRAND.title);

    expect(rootContainer.baseElement?.querySelector('.ant-pro-form-login-desc')?.textContent).toBe(
      BRAND.subTitle,
    );

    rootContainer.unmount();
  });

  it('should login success', async () => {
    const rootContainer = render(<Login />);

    await rootContainer.findAllByText(BRAND.title);

    const userNameInput = await rootContainer.findByPlaceholderText('用户名'); // i18n-keep: placeholder from src/pages/User/Login/index.tsx

    act(() => {
      fireEvent.change(userNameInput, { target: { value: 'admin' } });
    });

    const passwordInput = await rootContainer.findByPlaceholderText('密码'); // i18n-keep: placeholder from src/pages/User/Login/index.tsx

    act(() => {
      fireEvent.change(passwordInput, { target: { value: 'admin123456' } });
    });

    const submitButton = await rootContainer.findByRole('button', { name: /登\s*录/ }); // i18n-keep: button label from src/pages/User/Login/index.tsx
    await submitButton.click();

    // Wait for conditions rather than a fixed sleep: the login chain (request mock → token write → redirect)
    // is all microtasks and finishes in milliseconds when idle, but a fixed 200ms is unreliable
    // under CPU oversubscription on shared machines; the old approach produced false failures under load
    await waitFor(() => {
      expect(localStorage.setItem).toHaveBeenCalledWith('token', 'test-token');
      expect(history.push).toHaveBeenCalledWith('/');
    });

    rootContainer.unmount();
  });
});
