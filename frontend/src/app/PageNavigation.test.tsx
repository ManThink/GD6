import { cleanup, render, screen } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { afterEach, describe, expect, it, vi } from 'vitest';

import { NetworkStatusPage } from '../features/netstatus/NetworkStatusPage';
import { OverviewPage } from '../features/overview/OverviewPage';
import { PageNavigationProvider, usePageNavigation, type PageComponent } from './PageNavigation';
import type { RouteKey } from './routes';

const task4Pages = {
  overview: OverviewPage,
  netstatus: NetworkStatusPage,
} satisfies Partial<Record<RouteKey, PageComponent>>;

function NavigationProbe() {
  const navigate = usePageNavigation();
  return <button type="button" onClick={() => navigate('wifi')}>Open Wi-Fi</button>;
}

function ExplicitNavigationProbe({ onNavigate }: { onNavigate: (route: RouteKey) => void }) {
  const navigate = usePageNavigation(onNavigate);
  return <button type="button" onClick={() => navigate('cellular')}>Open cellular</button>;
}

describe('PageNavigation', () => {
  afterEach(cleanup);

  it('provides no-prop registry pages with the shared typed navigation callback', async () => {
    const user = userEvent.setup();
    const onNavigate = vi.fn();
    render(<PageNavigationProvider onNavigate={onNavigate}><NavigationProbe /></PageNavigationProvider>);

    await user.click(screen.getByRole('button', { name: 'Open Wi-Fi' }));
    expect(onNavigate).toHaveBeenCalledWith('wifi');
    expect(Object.keys(task4Pages)).toEqual(['overview', 'netstatus']);
  });

  it('keeps an explicit navigation callback usable without a provider', async () => {
    const user = userEvent.setup();
    const onNavigate = vi.fn();
    render(<ExplicitNavigationProbe onNavigate={onNavigate} />);

    await user.click(screen.getByRole('button', { name: 'Open cellular' }));
    expect(onNavigate).toHaveBeenCalledWith('cellular');
  });
});
