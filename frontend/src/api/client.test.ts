import { afterEach, beforeEach, describe, expect, it, vi } from 'vitest';

import { ApiClient, ApiError } from './client';

class UploadTransport {
  static instance: UploadTransport | undefined;
  static sendCalls = 0;
  static sendError: Error | null = null;

  readonly upload = { onprogress: null as ((event: ProgressEvent) => void) | null };
  readonly headers = new Map<string, string>();
  method = '';
  path = '';
  sent: Document | XMLHttpRequestBodyInit | null = null;
  status = 200;
  responseText = '{"ok":true,"size":3}';
  onload: (() => void) | null = null;
  onerror: (() => void) | null = null;
  onabort: (() => void) | null = null;
  abortCalls = 0;
  private didSend = false;

  constructor() {
    UploadTransport.instance = this;
  }

  static reset(): void {
    UploadTransport.instance = undefined;
    UploadTransport.sendCalls = 0;
    UploadTransport.sendError = null;
  }

  open(method: string, path: string): void {
    this.method = method;
    this.path = path;
  }

  setRequestHeader(name: string, value: string): void {
    this.headers.set(name, value);
  }

  send(body: Document | XMLHttpRequestBodyInit | null): void {
    UploadTransport.sendCalls += 1;
    if (UploadTransport.sendError) throw UploadTransport.sendError;
    this.didSend = true;
    this.sent = body;
  }

  abort(): void {
    this.abortCalls += 1;
    // Browsers do not have to dispatch abort for an XHR that was never sent.
    if (this.didSend) this.onabort?.();
  }
}

function useUploadTransport(): void {
  vi.stubGlobal('XMLHttpRequest', UploadTransport);
}

function currentUpload(): UploadTransport {
  if (!UploadTransport.instance) throw new Error('expected an XMLHttpRequest instance');
  return UploadTransport.instance;
}

describe('ApiClient', () => {
  beforeEach(() => {
    localStorage.clear();
    UploadTransport.reset();
  });

  afterEach(() => {
    vi.unstubAllGlobals();
    vi.restoreAllMocks();
  });

  it('injects the bearer token, serializes JSON, and parses a JSON response', async () => {
    const fetchTransport = vi.fn(async (_input: RequestInfo | URL, _init?: RequestInit) =>
      new Response(JSON.stringify({ applied: true }), {
        headers: { 'Content-Type': 'application/json' },
      }),
    );
    vi.stubGlobal('fetch', fetchTransport);
    const client = new ApiClient();
    client.setToken('session-token');

    const result = await client.request<{ applied: boolean }>({
      method: 'PUT',
      path: '/api/example',
      json: { enabled: true },
    });

    expect(result).toEqual({ applied: true });
    expect(fetchTransport).toHaveBeenCalledOnce();
    const [input, init] = fetchTransport.mock.calls[0]!;
    expect(input).toBe('/api/example');
    expect(init?.method).toBe('PUT');
    expect(new Headers(init?.headers).get('Authorization')).toBe('Bearer session-token');
    expect(new Headers(init?.headers).get('Content-Type')).toBe('application/json');
    expect(init?.body).toBe('{"enabled":true}');
  });

  it('falls back to response text when the response is not JSON', async () => {
    vi.stubGlobal('fetch', vi.fn(async () => new Response('plain firmware response')));

    const result = await new ApiClient().request<string>({
      method: 'GET',
      path: '/api/text',
    });

    expect(result).toBe('plain firmware response');
  });

  it('returns a Blob without consuming it as text', async () => {
    vi.stubGlobal('fetch', vi.fn(async () => new Response('downloaded logs')));

    const result = await new ApiClient().request<Blob>({
      method: 'GET',
      path: '/api/logs/download',
      responseType: 'blob',
    });

    expect(result.size).toBe(15);
    expect(result.type).toContain('text/plain');
    expect(await result.text()).toBe('downloaded logs');
  });

  it('clears the token, notifies once, and exposes status and body on a 401 ApiError', async () => {
    vi.stubGlobal(
      'fetch',
      vi.fn(async () =>
        new Response(JSON.stringify({ error: 'token expired', code: 'expired' }), {
          status: 401,
          headers: { 'Content-Type': 'application/json' },
        }),
      ),
    );
    const client = new ApiClient();
    client.setToken('expired-token');
    const unauthorized = vi.fn(() => {
      expect(client.token()).toBe('');
    });
    client.onUnauthorized(unauthorized);

    const request = client.request({ method: 'GET', path: '/api/status' });

    await expect(request).rejects.toMatchObject({
      name: 'ApiError',
      message: 'token expired',
      status: 401,
      body: { error: 'token expired', code: 'expired' },
    });
    await expect(request).rejects.toBeInstanceOf(ApiError);
    expect(client.token()).toBe('');
    expect(unauthorized).toHaveBeenCalledOnce();
  });

  it('uploads raw bytes and reports progress as a clamped fraction', async () => {
    useUploadTransport();
    const client = new ApiClient();
    client.setToken('upload-token');
    const progress: number[] = [];
    const bytes = new Uint8Array([1, 2, 3]).buffer;

    const resultPromise = client.upload<{ ok: boolean; size: number }>({
      path: '/api/firmware/upload',
      data: bytes,
      onProgress: (fraction) => progress.push(fraction),
    });
    const xhr = currentUpload();
    xhr.upload.onprogress?.({ lengthComputable: true, loaded: 25, total: 100 } as ProgressEvent);
    xhr.upload.onprogress?.({ lengthComputable: true, loaded: 150, total: 100 } as ProgressEvent);
    xhr.onload?.();

    await expect(resultPromise).resolves.toEqual({ ok: true, size: 3 });
    expect(xhr.method).toBe('POST');
    expect(xhr.path).toBe('/api/firmware/upload');
    expect(xhr.headers.get('Authorization')).toBe('Bearer upload-token');
    expect(xhr.headers.get('Content-Type')).toBe('application/octet-stream');
    expect(xhr.sent).toBe(bytes);
    expect(progress).toEqual([0.25, 1]);
  });

  it('rejects a pre-aborted upload without sending even when XHR emits no abort event', async () => {
    useUploadTransport();
    const controller = new AbortController();
    controller.abort();

    const upload = new ApiClient().upload({
      path: '/api/firmware/upload',
      data: new ArrayBuffer(1),
      onProgress: vi.fn(),
      signal: controller.signal,
    });
    const outcome = await Promise.race([
      upload.then(
        () => ({ state: 'resolved' as const, error: null }),
        (error: unknown) => ({ state: 'rejected' as const, error }),
      ),
      new Promise<{ state: 'pending'; error: null }>((resolve) =>
        setTimeout(() => resolve({ state: 'pending', error: null }), 0),
      ),
    ]);

    expect(outcome).toMatchObject({ state: 'rejected', error: { name: 'AbortError' } });
    expect(UploadTransport.sendCalls).toBe(0);
  });

  it('removes the abort listener after a successful upload', async () => {
    useUploadTransport();
    const controller = new AbortController();
    const add = vi.spyOn(controller.signal, 'addEventListener');
    const remove = vi.spyOn(controller.signal, 'removeEventListener');

    const upload = new ApiClient().upload({
      path: '/api/fs/upload',
      data: new ArrayBuffer(1),
      onProgress: vi.fn(),
      signal: controller.signal,
    });
    currentUpload().onload?.();
    await expect(upload).resolves.toEqual({ ok: true, size: 3 });

    const listener = add.mock.calls[0]?.[1];
    expect(listener).toEqual(expect.any(Function));
    expect(remove).toHaveBeenCalledWith('abort', listener);
  });

  it('parses upload HTTP errors and removes the abort listener on load', async () => {
    useUploadTransport();
    const controller = new AbortController();
    const add = vi.spyOn(controller.signal, 'addEventListener');
    const remove = vi.spyOn(controller.signal, 'removeEventListener');
    const upload = new ApiClient().upload({
      path: '/api/fs/upload',
      data: new ArrayBuffer(1),
      onProgress: vi.fn(),
      signal: controller.signal,
    });
    const xhr = currentUpload();
    xhr.status = 409;
    xhr.responseText = '{"error":"another upload in progress"}';
    xhr.onload?.();

    await expect(upload).rejects.toMatchObject({
      name: 'ApiError',
      message: 'another upload in progress',
      status: 409,
      body: { error: 'another upload in progress' },
    });
    expect(remove).toHaveBeenCalledWith('abort', add.mock.calls[0]?.[1]);
  });

  it('clears the token and notifies once for an upload 401', async () => {
    useUploadTransport();
    const client = new ApiClient();
    client.setToken('expired-upload-token');
    const unauthorized = vi.fn();
    client.onUnauthorized(unauthorized);
    const upload = client.upload({
      path: '/api/firmware/upload',
      data: new ArrayBuffer(1),
      onProgress: vi.fn(),
    });
    const xhr = currentUpload();
    xhr.status = 401;
    xhr.responseText = '{"error":"token expired"}';
    xhr.onload?.();
    xhr.onload?.();

    await expect(upload).rejects.toMatchObject({ status: 401, message: 'token expired' });
    expect(client.token()).toBe('');
    expect(unauthorized).toHaveBeenCalledOnce();
  });

  it('rejects upload network errors and removes the abort listener', async () => {
    useUploadTransport();
    const controller = new AbortController();
    const add = vi.spyOn(controller.signal, 'addEventListener');
    const remove = vi.spyOn(controller.signal, 'removeEventListener');
    const upload = new ApiClient().upload({
      path: '/api/firmware/upload',
      data: new ArrayBuffer(1),
      onProgress: vi.fn(),
      signal: controller.signal,
    });
    currentUpload().onerror?.();

    await expect(upload).rejects.toMatchObject({
      name: 'ApiError',
      message: 'Network request failed',
      status: 0,
    });
    expect(remove).toHaveBeenCalledWith('abort', add.mock.calls[0]?.[1]);
  });

  it('removes the abort listener when an in-flight upload is aborted', async () => {
    useUploadTransport();
    const controller = new AbortController();
    const add = vi.spyOn(controller.signal, 'addEventListener');
    const remove = vi.spyOn(controller.signal, 'removeEventListener');
    const upload = new ApiClient().upload({
      path: '/api/firmware/upload',
      data: new ArrayBuffer(1),
      onProgress: vi.fn(),
      signal: controller.signal,
    });

    controller.abort();

    await expect(upload).rejects.toMatchObject({ name: 'AbortError' });
    expect(currentUpload().abortCalls).toBe(1);
    expect(remove).toHaveBeenCalledWith('abort', add.mock.calls[0]?.[1]);
  });

  it('removes the abort listener when sending throws synchronously', async () => {
    useUploadTransport();
    const controller = new AbortController();
    const add = vi.spyOn(controller.signal, 'addEventListener');
    const remove = vi.spyOn(controller.signal, 'removeEventListener');
    const sendError = new Error('send failed');
    UploadTransport.sendError = sendError;

    const upload = new ApiClient().upload({
      path: '/api/firmware/upload',
      data: new ArrayBuffer(1),
      onProgress: vi.fn(),
      signal: controller.signal,
    });

    await expect(upload).rejects.toBe(sendError);
    expect(remove).toHaveBeenCalledWith('abort', add.mock.calls[0]?.[1]);
  });
});
