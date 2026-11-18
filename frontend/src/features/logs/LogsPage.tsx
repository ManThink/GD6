import {
  useEffect,
  useLayoutEffect,
  useMemo,
  useRef,
  useState,
  type ReactNode,
} from 'react';

import { useApi } from '../../api/context';
import type { LogEntry, LogLevel, LogResponse } from '../../api/types';
import { useConfirm } from '../../components/Dialog';
import { Card, Field, StatusPill } from '../../components/Form';
import { Icon } from '../../components/Icon';
import { useToast } from '../../components/Toast';
import { usePolling } from '../../hooks/usePolling';
import { LANGUAGE_TAGS } from '../../i18n/catalog';
import { useI18n } from '../../i18n/I18nProvider';
import { filterLogs, formatLogTimestamp, LOG_LEVELS, mergeLogEntries } from './model';

const POLL_INTERVAL_MS = 2_000;
const LOG_REQUEST_TIMEOUT_MS = 1_500;
const PAGE_SIZE = 200;
const MAX_TAGS = 30;

interface PollResult {
  generation: number;
  response: LogResponse;
}

function errorDetail(error: unknown): string | null {
  if (error instanceof Error && error.message) return error.message;
  if (typeof error === 'string' && error) return error;
  return null;
}

function isNamedError(error: unknown, name: string): boolean {
  return typeof error === 'object'
    && error !== null
    && 'name' in error
    && (error as { name?: unknown }).name === name;
}

async function loadLogsWithDeadline(
  load: (signal: AbortSignal) => Promise<LogResponse>,
  signal: AbortSignal,
): Promise<LogResponse> {
  const controller = new AbortController();
  const timeoutError = new DOMException('Log request timed out', 'TimeoutError');
  const abortError = new DOMException('Aborted', 'AbortError');
  let timedOut = false;
  let timeout = 0;
  let rejectExternalAbort: ((error: DOMException) => void) | undefined;
  const externalAbort = new Promise<never>((_resolve, reject) => {
    rejectExternalAbort = reject;
  });
  const abort = () => {
    controller.abort();
    rejectExternalAbort?.(abortError);
  };
  if (signal.aborted) abort();
  else signal.addEventListener('abort', abort, { once: true });

  const deadline = new Promise<never>((_resolve, reject) => {
    timeout = window.setTimeout(() => {
      timedOut = true;
      reject(timeoutError);
      controller.abort();
    }, LOG_REQUEST_TIMEOUT_MS);
  });
  const request = load(controller.signal).catch((error: unknown) => {
    if (timedOut && isNamedError(error, 'AbortError')) throw timeoutError;
    throw error;
  });

  try {
    return await Promise.race([request, deadline, externalAbort]);
  } finally {
    window.clearTimeout(timeout);
    signal.removeEventListener('abort', abort);
  }
}

function waitForAbort<T>(operation: Promise<T>, signal: AbortSignal): Promise<T> {
  return new Promise<T>((resolve, reject) => {
    const abort = () => {
      signal.removeEventListener('abort', abort);
      reject(new DOMException('Aborted', 'AbortError'));
    };
    if (signal.aborted) {
      abort();
      return;
    }
    signal.addEventListener('abort', abort, { once: true });
    void operation.then(
      (value) => {
        signal.removeEventListener('abort', abort);
        resolve(value);
      },
      (error: unknown) => {
        signal.removeEventListener('abort', abort);
        reject(error);
      },
    );
  });
}

function PollError({ error, retry }: { error: unknown; retry: () => void }) {
  const { t } = useI18n();
  const timedOut = isNamedError(error, 'TimeoutError');
  return (
    <div className="logs-poll-error" role="alert">
      <div>
        <strong>{t(timedOut ? 'logs.timeoutTitle' : 'logs.pollFailed')}</strong>
        <span>{timedOut ? t('logs.timeoutMessage') : errorDetail(error) ?? t('async.error.message')}</span>
      </div>
      <button type="button" className="wc-btn ghost sm" onClick={retry}>
        <Icon name="refresh" />
        {t('common.actions.retry')}
      </button>
    </div>
  );
}

function LogViewportContent({
  entries,
  loaded,
  error,
  retry,
}: {
  entries: readonly LogEntry[];
  loaded: boolean;
  error: unknown | null;
  retry: () => void;
}): ReactNode {
  const { t } = useI18n();
  if (!loaded) return <div className="logs-state" role="status">{t('logs.loading')}</div>;
  if (error && entries.length === 0) return <PollError error={error} retry={retry} />;
  if (entries.length === 0) return <div className="logs-state" role="status">{t('logs.empty')}</div>;
  return entries.map((item) => (
    <div className="logs-line" key={item.seq}>
      <span className="logs-timestamp" title={`${formatLogTimestamp(item.ts_ms)} s`}>
        {item.local_time || formatLogTimestamp(item.ts_ms)}
      </span>
      <span className={`logs-level logs-level-${item.level}`}>{item.level}</span>
      <span className="logs-message"><span className="logs-tag">[{item.tag}]</span> {item.msg}</span>
    </div>
  ));
}

export function LogsPage() {
  const api = useApi();
  const confirm = useConfirm();
  const { pushToast } = useToast();
  const { language, t } = useI18n();
  const [entries, setEntries] = useState<LogEntry[]>([]);
  const [level, setLevel] = useState<LogLevel | 'all'>('all');
  const [tag, setTag] = useState('all');
  const [message, setMessage] = useState('');
  const [paused, setPaused] = useState(false);
  const [autoScroll, setAutoScroll] = useState(true);
  const [loaded, setLoaded] = useState(false);
  const [pollError, setPollError] = useState<unknown | null>(null);
  const [lastUpdated, setLastUpdated] = useState<Date | null>(null);
  const [clearing, setClearing] = useState(false);
  const [downloading, setDownloading] = useState(false);
  const afterRef = useRef(0);
  const generationRef = useRef(0);
  const viewportRef = useRef<HTMLDivElement | null>(null);
  const mountedRef = useRef(false);
  const objectUrlsRef = useRef(new Set<string>());
  const downloadControllerRef = useRef<AbortController | null>(null);

  useEffect(() => {
    mountedRef.current = true;
    const objectUrls = objectUrlsRef.current;
    return () => {
      mountedRef.current = false;
      downloadControllerRef.current?.abort();
      downloadControllerRef.current = null;
      for (const url of objectUrls) URL.revokeObjectURL(url);
      objectUrls.clear();
    };
  }, []);

  const { refresh } = usePolling<PollResult>(
    async (signal) => ({
      generation: generationRef.current,
      response: await loadLogsWithDeadline(
        (requestSignal) => api.logs(afterRef.current, PAGE_SIZE, requestSignal),
        signal,
      ),
    }),
    {
      intervalMs: POLL_INTERVAL_MS,
      enabled: !paused && !clearing,
      onData: ({ generation, response }) => {
        if (generation !== generationRef.current) return;
        afterRef.current = response.last_seq;
        setEntries((current) => mergeLogEntries(current, response.entries));
        setLoaded(true);
        setPollError(null);
        setLastUpdated(new Date());
      },
      onError: (error) => {
        setLoaded(true);
        setPollError(error);
      },
    },
  );

  const tags = useMemo(() => {
    const values = new Set<string>();
    for (const item of entries) {
      values.add(item.tag);
      if (values.size === MAX_TAGS) break;
    }
    return [...values];
  }, [entries]);

  useEffect(() => {
    if (tag !== 'all' && !tags.includes(tag)) setTag('all');
  }, [tag, tags]);

  const filtered = useMemo(
    () => filterLogs(entries, { level, tag, message }),
    [entries, level, message, tag],
  );

  useLayoutEffect(() => {
    if (!autoScroll || !viewportRef.current) return;
    viewportRef.current.scrollTop = viewportRef.current.scrollHeight;
  }, [autoScroll, entries]);

  const clearLogs = async () => {
    if (clearing) return;
    const accepted = await confirm({
      title: t('logs.clearTitle'),
      message: t('logs.clearMessage'),
      confirmLabel: t('logs.clearAction'),
      kind: 'danger',
    });
    if (!accepted || !mountedRef.current) return;

    generationRef.current += 1;
    setClearing(true);
    try {
      await api.logsClear();
      if (!mountedRef.current) return;
      afterRef.current = 0;
      setEntries([]);
      setTag('all');
      setPollError(null);
      setLoaded(true);
      setLastUpdated(null);
      pushToast({ kind: 'success', title: t('logs.cleared') });
    } catch (error: unknown) {
      if (mountedRef.current) {
        pushToast({
          kind: 'error',
          title: t('logs.clearFailed'),
          message: errorDetail(error) ?? t('async.error.message'),
        });
      }
    } finally {
      if (mountedRef.current) setClearing(false);
    }
  };

  const downloadLogs = async () => {
    if (downloading || downloadControllerRef.current) return;
    const controller = new AbortController();
    downloadControllerRef.current = controller;
    setDownloading(true);
    let url: string | null = null;
    let anchor: HTMLAnchorElement | null = null;
    try {
      const blob = await waitForAbort(api.logsDownload(), controller.signal);
      if (!mountedRef.current) return;
      url = URL.createObjectURL(blob);
      objectUrlsRef.current.add(url);
      anchor = document.createElement('a');
      anchor.href = url;
      anchor.download = 'system-logs.txt';
      document.body.appendChild(anchor);
      anchor.click();
      pushToast({ kind: 'success', title: t('logs.downloadSucceeded') });
    } catch (error: unknown) {
      if (mountedRef.current) {
        pushToast({
          kind: 'error',
          title: t('logs.downloadFailed'),
          message: errorDetail(error) ?? t('async.error.message'),
        });
      }
    } finally {
      anchor?.remove();
      if (url) {
        URL.revokeObjectURL(url);
        objectUrlsRef.current.delete(url);
      }
      if (downloadControllerRef.current === controller) downloadControllerRef.current = null;
      if (mountedRef.current) setDownloading(false);
    }
  };

  const formattedUpdate = lastUpdated?.toLocaleTimeString(LANGUAGE_TAGS[language], {
    hour: '2-digit',
    minute: '2-digit',
    second: '2-digit',
  });

  const actions = (
    <div className="logs-actions">
      <StatusPill kind={paused ? 'neutral' : 'success'}>
        <span className="logs-live-dot" aria-hidden="true" />
        {t(paused ? 'logs.paused' : 'logs.live')}
      </StatusPill>
      <button type="button" className="wc-btn ghost sm" disabled={clearing} onClick={() => setPaused((current) => !current)}>
        {t(paused ? 'logs.resume' : 'logs.pause')}
      </button>
      <button type="button" className="wc-btn danger sm" disabled={clearing} onClick={() => void clearLogs()}>
        {clearing ? t('logs.clearing') : t('logs.clear')}
      </button>
      <button type="button" className="wc-btn ghost sm" disabled={downloading} onClick={() => void downloadLogs()}>
        {downloading ? t('logs.downloading') : t('logs.download')}
      </button>
      <label className="logs-auto-scroll">
        <input type="checkbox" checked={autoScroll} onChange={(event) => setAutoScroll(event.currentTarget.checked)} />
        {t('logs.autoScroll')}
      </label>
    </div>
  );

  return (
    <div className="logs-page">
      <h1 className="page-heading">{t('logs.pageTitle')}</h1>
      <div className="wc-oneliner"><Icon name="info" /><span>{t('logs.intro')}</span></div>
      <Card
        className="logs-card"
        title={<span className="card-title-content"><Icon name="log" />{t('logs.cardTitle')}</span>}
        actions={actions}
      >
        <div className="wc-form4 logs-filters">
          <Field id="logs-level" label={t('logs.level')}>
            <select
              className="wc-select"
              value={level}
              onChange={(event) => setLevel(event.currentTarget.value as LogLevel | 'all')}
            >
              <option value="all">{t('logs.all')}</option>
              {LOG_LEVELS.map((item) => <option key={item} value={item}>{item}</option>)}
            </select>
          </Field>
          <Field id="logs-tag" label={t('logs.component')} hint={t('logs.componentHint')}>
            <select className="wc-select" value={tag} onChange={(event) => setTag(event.currentTarget.value)}>
              <option value="all">{t('logs.all')}</option>
              {tags.map((item) => <option key={item} value={item}>{item}</option>)}
            </select>
          </Field>
          <Field id="logs-message" label={t('logs.messageFilter')} hint={t('logs.messageHint')}>
            <input
              className="wc-input"
              type="search"
              value={message}
              placeholder={t('logs.messagePlaceholder')}
              onChange={(event) => setMessage(event.currentTarget.value)}
            />
          </Field>
          <div className="logs-count-field">
            <span>{t('logs.display')}</span>
            <div className="logs-count" role="status" aria-live="polite">
              <strong>{filtered.length}</strong>
              <span>{t('logs.entries')} · {formattedUpdate ? `${t('logs.updatedAt')} ${formattedUpdate}` : t('logs.notUpdated')}</span>
            </div>
          </div>
        </div>

        {pollError && entries.length > 0 ? <PollError error={pollError} retry={refresh} /> : null}
        <div
          ref={viewportRef}
          className="logs-viewport"
          role="log"
          aria-label={t('logs.viewportLabel')}
          aria-busy={!loaded}
          tabIndex={0}
        >
          <LogViewportContent
            entries={filtered}
            loaded={loaded}
            error={entries.length === 0 ? pollError : null}
            retry={refresh}
          />
        </div>
      </Card>
    </div>
  );
}
