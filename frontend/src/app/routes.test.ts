import { describe, expect, it } from 'vitest';
import { ROUTES, ROUTE_KEYS, parseRoute, routeHash } from './routes';

describe('route metadata', () => {
  it.each([
    ['#/system', 'overview'],
    ['#/lte', 'cellular'],
    ['#/not-real', 'overview'],
    ['#/toString', 'overview'],
    ['#/wifi', 'wifi'],
    ['', 'overview'],
  ] as const)('parses %s as %s', (hash, expected) => {
    expect(parseRoute(hash)).toBe(expected);
  });

  it('uses one definition per valid route and generates canonical hashes', () => {
    expect(ROUTES.map(({ key }) => key)).toEqual([...ROUTE_KEYS]);
    expect(new Set(ROUTES.map(({ key }) => key)).size).toBe(ROUTE_KEYS.length);

    for (const route of ROUTES) {
      expect(routeHash(route.key)).toBe(`#/${route.key}`);
      expect(parseRoute(routeHash(route.key))).toBe(route.key);
      expect(route.labelKey).toBe(`nav.${route.key}`);
      expect(route.icon).not.toBe('');
      expect(['status', 'lorawan', 'network', 'system']).toContain(route.group);
    }
  });
});
