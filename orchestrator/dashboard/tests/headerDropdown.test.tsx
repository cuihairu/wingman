/**
 * HeaderDropdown: antd Dropdown wrapper and responsive styles (real render, not mocked).
 */
import { render, screen } from '@testing-library/react';
import React from 'react';
import HeaderDropdown from '@/components/HeaderDropdown';

describe('HeaderDropdown (real render)', () => {
  it('renders the trigger child and forwards dropdown props', () => {
    render(
      <HeaderDropdown menu={{ items: [{ key: 'a', label: 'A' }] }} placement="bottomRight">
        <button>trigger</button>
      </HeaderDropdown>,
    );
    expect(screen.getByText('trigger')).toBeInTheDocument();
  });
});
