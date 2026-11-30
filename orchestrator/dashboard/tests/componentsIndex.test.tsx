/**
 * Component barrel (src/components/index.ts): compiled re-exports exist as getters;
 * access each one to ensure the export mapping is complete; also render Footer via
 * the barrel to verify availability.
 */
import { render, screen } from '@testing-library/react';
import React from 'react';

import * as components from '@/components';

describe('components barrel', () => {
  it('all exported components are accessible (re-export getters work)', () => {
    expect(components.Footer).toBeDefined();
    expect(components.Question).toBeDefined();
    expect(components.SelectLang).toBeDefined();
    expect(components.AvatarDropdown).toBeDefined();
    expect(components.AvatarName).toBeDefined();
    expect(components.PageStatePanel).toBeDefined();
    expect(components.ScreenshotView).toBeDefined();
  });

  it('renders the Footer through the barrel', () => {
    const { container } = render(<components.Footer />);
    expect(container.querySelector('footer, .ant-pro-global-footer')).not.toBeNull();
    expect(screen.getAllByText(/Wingman/).length).toBeGreaterThan(0);
  });
});
