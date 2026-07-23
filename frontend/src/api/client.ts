const TOKEN_KEY = 'lgw_token';

export type ApiMethod = 'GET' | 'POST' | 'PUT' | 'DELETE';
export type ApiResponseType = 'auto' | 'json' | 'text' | 'blob';

export interface ApiRequestOptions {
  method: ApiMethod;
  path: string;
  json?: unknown;
  body?: BodyInit | null;
  responseType?: ApiResponseType;
  signal?: AbortSignal;
}

export interface ApiUploadOptions {
  path: string;
  data: ArrayBuffer;
  onProgress: (fraction: number) => void;
  signal?: AbortSignal;
}

export class ApiError extends Error {
  readonly status: number;
  readonly body: unknown;

  constructor(message: string, status: number, body: unknown) {
    super(message);
    this.name = 'ApiError';
    this.status = status;
    this.body = body;
  }
}

function parseText(text: string): unknown {
  if (!text) return null;
  try {
    return JSON.parse(text) as unknown;
  } catch {
    return text;
  }
}

function errorMessage(status: number, body: unknown): string {
  if (typeof body === 'object' && body !== null && 'error' in body) {
    const error = (body as { error?: unknown }).error;
    if (typeof error === 'string') return error;
  }
  if (typeof body === 'string' && body) return body;
  return `HTTP ${status}`;
}

export class ApiClient {
  private readonly unauthorizedListeners = new Set<() => void>();

  token(): string {
    return localStorage.getItem(TOKEN_KEY) ?? '';
  }

  setToken(token: string | null): void {
    if (token) {
      localStorage.setItem(TOKEN_KEY, token);
    } else {
      localStorage.removeItem(TOKEN_KEY);
    }
  }

  onUnauthorized(listener: () => void): () => void {
    this.unauthorizedListeners.add(listener);
    return () => this.unauthorizedListeners.delete(listener);
  }

  async request<T>(options: ApiRequestOptions): Promise<T> {
    const headers = new Headers();
    const token = this.token();
    if (token) headers.set('Authorization', `Bearer ${token}`);

    let body = options.body;
    if (options.json !== undefined) {
      headers.set('Content-Type', 'application/json');
      body = JSON.stringify(options.json);
    }

    const response = await fetch(options.path, {
      method: options.method,
      headers,
      body,
      signal: options.signal,
    });

    if (!response.ok) {
      const errorBody = parseText(await response.text());
      if (response.status === 401) this.notifyUnauthorized();
      throw new ApiError(errorMessage(response.status, errorBody), response.status, errorBody);
    }

    if (options.responseType === 'blob') return (await response.blob()) as T;
    const text = await response.text();
    if (options.responseType === 'text') return text as T;
    return parseText(text) as T;
  }

  upload<T>(options: ApiUploadOptions): Promise<T> {
    if (options.signal?.aborted) {
      return Promise.reject(new DOMException('The operation was aborted.', 'AbortError'));
    }

    return new Promise<T>((resolve, reject) => {
      const xhr = new XMLHttpRequest();
      const signal = options.signal;
      let settled = false;
      const abortUpload = () => xhr.abort();
      const cleanup = () => {
        signal?.removeEventListener('abort', abortUpload);
        xhr.onload = null;
        xhr.onerror = null;
        xhr.onabort = null;
        xhr.upload.onprogress = null;
      };
      const resolveOnce = (value: T) => {
        if (settled) return;
        settled = true;
        cleanup();
        resolve(value);
      };
      const rejectOnce = (error: unknown) => {
        if (settled) return;
        settled = true;
        cleanup();
        reject(error);
      };

      xhr.open('POST', options.path);
      xhr.setRequestHeader('Content-Type', 'application/octet-stream');
      const token = this.token();
      if (token) xhr.setRequestHeader('Authorization', `Bearer ${token}`);

      xhr.upload.onprogress = (event) => {
        if (!event.lengthComputable || event.total <= 0) return;
        options.onProgress(Math.max(0, Math.min(1, event.loaded / event.total)));
      };

      xhr.onload = () => {
        if (settled) return;
        const responseBody = parseText(xhr.responseText);
        if (xhr.status >= 200 && xhr.status < 300) {
          resolveOnce(responseBody as T);
          return;
        }
        if (xhr.status === 401) this.notifyUnauthorized();
        rejectOnce(new ApiError(errorMessage(xhr.status, responseBody), xhr.status, responseBody));
      };
      xhr.onerror = () => rejectOnce(new ApiError('Network request failed', 0, null));
      xhr.onabort = () => rejectOnce(new DOMException('The operation was aborted.', 'AbortError'));

      if (signal) {
        signal.addEventListener('abort', abortUpload, { once: true });
      }
      try {
        xhr.send(options.data);
      } catch (error) {
        rejectOnce(error);
      }
    });
  }

  private notifyUnauthorized(): void {
    this.setToken(null);
    for (const listener of this.unauthorizedListeners) {
      try {
        listener();
      } catch {
        // Listener failures must not replace the HTTP error from the request.
      }
    }
  }
}
