import { render, screen } from '@testing-library/react';
import { expect, test } from 'vitest';

function TypedFixture({ label }: { label: string }) {
  return <button type="button">{label}</button>;
}

test('renders a strictly typed TSX fixture', () => {
  render(<TypedFixture label="ready" />);
  expect(screen.getByRole('button', { name: 'ready' })).toBeInTheDocument();
});
