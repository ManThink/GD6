import { act, renderHook, waitFor } from '@testing-library/react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { useAsyncResource } from './useAsyncResource';
import { usePolling } from './usePolling';

afterEach(() => {
  vi.useRealTimers();
});

describe('useAsyncResource', () => {
  it('loads immediately and distinguishes success from empty data', async () => {
    const success = renderHook(() => useAsyncResource(async () => ['gateway']));
    expect(success.result.current.status).toBe('loading');
    await waitFor(() => expect(success.result.current.status).toBe('success'));
    if (success.result.current.status === 'success') {
      expect(success.result.current.data).toEqual(['gateway']);
    }

    const empty = renderHook(() =>
      useAsyncResource(async () => [] as string[], { isEmpty: (items) => items.length === 0 }),
    );
    await waitFor(() => expect(empty.result.current.status).toBe('empty'));
  });

  it('aborts on retry, ignores stale completion, and aborts on unmount', async () => {
    const requests: Array<{
      signal: AbortSignal;
      resolve: (value: string) => void;
    }> = [];
    const load = (signal: AbortSignal) =>
      new Promise<string>((resolve) => requests.push({ signal, resolve }));

    const hook = renderHook(() => useAsyncResource(load));
    expect(requests).toHaveLength(1);

    act(() => hook.result.current.retry());
    expect(requests[0]?.signal.aborted).toBe(true);
    expect(requests).toHaveLength(2);

    await act(async () => requests[0]?.resolve('stale'));
    expect(hook.result.current.status).toBe('loading');

    await act(async () => requests[1]?.resolve('fresh'));
    expect(hook.result.current).toMatchObject({ status: 'success', data: 'fresh' });

    act(() => hook.result.current.retry());
    expect(requests).toHaveLength(3);
    hook.unmount();
    expect(requests[2]?.signal.aborted).toBe(true);
  });

  it('classifies a request that exceeds its deadline as timeout', async () => {
    vi.useFakeTimers();
    const hook = renderHook(() =>
      useAsyncResource(() => new Promise<string>(() => undefined), { timeoutMs: 250 }),
    );

    await act(async () => vi.advanceTimersByTimeAsync(250));
    expect(hook.result.current.status).toBe('timeout');
  });
});

describe('usePolling', () => {
  it('runs immediately, aborts the prior request on each tick, and stops on unmount', async () => {
    vi.useFakeTimers();
    const signals: AbortSignal[] = [];
    const poll = vi.fn((signal: AbortSignal) => {
      signals.push(signal);
      return new Promise<number>(() => undefined);
    });

    const hook = renderHook(() => usePolling(poll, { intervalMs: 1_000 }));
    expect(poll).toHaveBeenCalledTimes(1);

    await act(async () => vi.advanceTimersByTimeAsync(1_000));
    expect(signals[0]?.aborted).toBe(true);
    expect(poll).toHaveBeenCalledTimes(2);

    hook.unmount();
    expect(signals[1]?.aborted).toBe(true);
    await vi.advanceTimersByTimeAsync(5_000);
    expect(poll).toHaveBeenCalledTimes(2);
  });

  it('publishes only the newest response and can be disabled', async () => {
    const resolvers: Array<(value: number) => void> = [];
    const onData = vi.fn();
    const hook = renderHook(
      ({ enabled }) =>
        usePolling(() => new Promise<number>((resolve) => resolvers.push(resolve)), {
          intervalMs: 10_000,
          enabled,
          onData,
        }),
      { initialProps: { enabled: true } },
    );

    expect(resolvers).toHaveLength(1);
    act(() => hook.result.current.refresh());
    expect(resolvers).toHaveLength(2);
    await act(async () => resolvers[0]?.(1));
    expect(onData).not.toHaveBeenCalled();
    await act(async () => resolvers[1]?.(2));
    expect(onData).toHaveBeenLastCalledWith(2);

    hook.rerender({ enabled: false });
    act(() => hook.result.current.refresh());
    expect(resolvers).toHaveLength(2);
  });
});
