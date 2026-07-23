import { cleanup, render } from '@testing-library/react';
import { afterEach, describe, expect, it } from 'vitest';

import { Icon, type IconName } from './Icon';

describe('Icon', () => {
  afterEach(cleanup);

  it('renders the shared typed SVG vocabulary as decorative artwork', () => {
    const names = ['overview', 'globe', 'server', 'radio', 'log', 'ns', 'pulse', 'shield', 'chip', 'link', 'copy', 'lock', 'alert'] as const satisfies readonly IconName[];
    const { container } = render(<>{names.map((name) => <Icon key={name} name={name} />)}</>);

    expect(container.querySelectorAll('svg.i[data-icon]')).toHaveLength(names.length);
    expect(container.querySelectorAll('svg[aria-hidden="true"]')).toHaveLength(names.length);
  });
});
