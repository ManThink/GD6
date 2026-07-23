import { act, cleanup, fireEvent, render, screen, waitFor, within } from '@testing-library/react';
import userEvent from '@testing-library/user-event';
import { useState } from 'react';
import { afterEach, describe, expect, it, vi } from 'vitest';
import { AsyncState } from './AsyncState';
import { DialogProvider, useConfirm } from './Dialog';
import { Field, Switch } from './Form';
import { PageErrorBoundary } from './PageErrorBoundary';
import { ToastProvider, useToast } from './Toast';
import { UploadZone } from './UploadZone';
import { LANGUAGES, catalogs } from '../i18n/catalog';
import { renderWithProviders } from '../test/render';

afterEach(() => {
  cleanup();
  vi.useRealTimers();
});

describe('AsyncState', () => {
  it.each([
    [{ status: 'loading' as const, retry: vi.fn() }, 'Loading'],
    [{ status: 'error' as const, error: new Error('offline'), retry: vi.fn() }, 'offline'],
    [{ status: 'timeout' as const, retry: vi.fn() }, 'timed out'],
    [{ status: 'empty' as const, retry: vi.fn() }, 'No data'],
  ])('renders the %s state', (state, expected) => {
    const view = renderWithProviders(<AsyncState state={state}>{() => null}</AsyncState>, {
      language: 'en',
    });
    expect(within(view.container).getAllByText(new RegExp(expected, 'i')).length).toBeGreaterThan(0);
  });

  it('renders successful data and retries recoverable failures', async () => {
    const retry = vi.fn();
    const user = userEvent.setup();
    const view = renderWithProviders(
      <AsyncState state={{ status: 'success', data: 'GD6', retry }}>
        {(data) => <strong>{data}</strong>}
      </AsyncState>,
      { language: 'en' },
    );
    expect(screen.getByText('GD6')).toBeInTheDocument();

    view.rerender(
      <AsyncState state={{ status: 'error', error: new Error('offline'), retry }}>
        {() => null}
      </AsyncState>,
    );
    await user.click(screen.getByRole('button', { name: /retry/i }));
    expect(retry).toHaveBeenCalledOnce();
  });
});

describe('form primitives', () => {
  it('associates a real label, stable help ids, and validation state with its control', () => {
    render(
      <Field id="broker" label="Broker" hint="mqtts://host" error="Required" required>
        <input />
      </Field>,
    );

    const input = screen.getByLabelText('Broker');
    expect(input).toHaveAttribute('id', 'broker');
    expect(input).toHaveAttribute('aria-describedby', 'broker-hint broker-error');
    expect(input).toHaveAttribute('aria-invalid', 'true');
    expect(screen.getByText('mqtts://host')).toHaveAttribute('id', 'broker-hint');
    expect(screen.getByText('Required')).toHaveAttribute('id', 'broker-error');
  });

  it('implements Switch with a native checkbox', async () => {
    const user = userEvent.setup();
    const onChange = vi.fn();
    render(<Switch label="Enable Wi-Fi" checked={false} onChange={onChange} />);
    const checkbox = screen.getByRole('checkbox', { name: 'Enable Wi-Fi' });
    await user.click(checkbox);
    expect(checkbox).toHaveAttribute('type', 'checkbox');
    expect(onChange).toHaveBeenCalledWith(true);
  });

  it('merges existing descriptions, preserves explicit validity, and exposes required state', () => {
    render(
      <>
        <p id="network-help">Existing network guidance</p>
        <Field id="address" label="Address" hint="IPv4 only" required>
          <input aria-describedby="network-help" aria-invalid="spelling" />
        </Field>
      </>,
    );

    const input = screen.getByLabelText('Address');
    expect(input).toHaveAttribute('aria-describedby', 'network-help address-hint');
    expect(input).toHaveAttribute('aria-invalid', 'spelling');
    expect(input).toHaveAttribute('aria-required', 'true');
  });
});

describe('PageErrorBoundary', () => {
  it('contains a render error and can retry without unmounting the application', async () => {
    const user = userEvent.setup();
    const consoleError = vi.spyOn(console, 'error').mockImplementation(() => undefined);
    const preventExpectedWindowError = (event: ErrorEvent) => event.preventDefault();
    window.addEventListener('error', preventExpectedWindowError);
    let shouldThrow = true;
    function FlakyChild() {
      if (shouldThrow) {
        throw new Error('broken page');
      }
      return <p>Recovered page</p>;
    }

    renderWithProviders(
      <div data-testid="application">
        <PageErrorBoundary onRetry={() => (shouldThrow = false)}>
          <FlakyChild />
        </PageErrorBoundary>
      </div>,
      { language: 'en' },
    );

    expect(screen.getByTestId('application')).toBeInTheDocument();
    expect(screen.getByRole('alert')).toHaveTextContent(/page could not be displayed/i);
    await user.click(screen.getByRole('button', { name: /retry/i }));
    expect(screen.getByText('Recovered page')).toBeInTheDocument();
    window.removeEventListener('error', preventExpectedWindowError);
    consoleError.mockRestore();
  });
});

describe('DialogProvider', () => {
  function ConfirmHarness({ action }: { action?: () => Promise<void> }) {
    const confirm = useConfirm();
    const [answer, setAnswer] = useState('pending');
    return (
      <div>
        <button
          type="button"
          onClick={async () => {
            const result = await confirm({
              title: 'Restart gateway?',
              message: 'Connections will be interrupted.',
              confirmLabel: 'Restart',
              action,
            });
            setAnswer(String(result));
          }}
        >
          Open
        </button>
        <output>{answer}</output>
      </div>
    );
  }

  it('resolves cancellation as false and restores focus', async () => {
    const user = userEvent.setup();
    renderWithProviders(<ConfirmHarness />, { language: 'en' });
    const opener = screen.getByRole('button', { name: 'Open' });
    opener.focus();
    await user.click(opener);
    expect(screen.getByRole('dialog')).toBeInTheDocument();
    await user.click(screen.getByRole('button', { name: 'Cancel' }));
    expect(await screen.findByText('false')).toBeInTheDocument();
    expect(opener).toHaveFocus();
  });

  it('restores the original external opener after an in-dialog replacement', async () => {
    const user = userEvent.setup();

    function InDialogReplacementHarness() {
      const confirm = useConfirm();
      const openReplacement = () => {
        void confirm({
          title: 'Replacement request',
          message: 'Replacement message',
        });
      };

      return (
        <button
          type="button"
          onClick={() => {
            void confirm({
              title: 'First request',
              message: (
                <button type="button" onClick={openReplacement}>
                  Replace programmatically
                </button>
              ),
            });
          }}
        >
          Open first focus request
        </button>
      );
    }

    renderWithProviders(<InDialogReplacementHarness />, { language: 'en' });
    const opener = screen.getByRole('button', { name: 'Open first focus request' });
    opener.focus();
    await user.click(opener);
    await user.click(screen.getByRole('button', { name: 'Replace programmatically' }));
    expect(screen.getByRole('dialog')).toHaveAccessibleName('Replacement request');

    await user.click(screen.getByRole('button', { name: 'Cancel' }));
    expect(opener).toHaveFocus();
  });

  it('cancels an idle confirmation with Escape', async () => {
    const user = userEvent.setup();
    renderWithProviders(<ConfirmHarness />, { language: 'en' });
    await user.click(screen.getByRole('button', { name: 'Open' }));
    await user.keyboard('{Escape}');
    expect(await screen.findByText('false')).toBeInTheDocument();
    expect(screen.queryByRole('dialog')).not.toBeInTheDocument();
  });

  it('traps focus and ignores Escape while an async action is busy', async () => {
    const user = userEvent.setup();
    let resolveAction: (() => void) | undefined;
    const action = vi.fn(() => new Promise<void>((resolve) => (resolveAction = resolve)));
    renderWithProviders(<ConfirmHarness action={action} />, { language: 'en' });
    await user.click(screen.getByRole('button', { name: 'Open' }));
    const cancel = screen.getByRole('button', { name: 'Cancel' });
    const confirm = screen.getByRole('button', { name: 'Restart' });
    confirm.focus();
    await user.keyboard('{Tab}');
    expect(cancel).toHaveFocus();
    await user.click(confirm);
    await user.keyboard('{Escape}');
    expect(screen.getByRole('dialog')).toBeInTheDocument();
    await act(async () => resolveAction?.());
    await waitFor(() => expect(screen.queryByRole('dialog')).not.toBeInTheDocument());
    expect(await screen.findByText('true')).toBeInTheDocument();
  });

  function ReplacementHarness({
    action,
    onFirstResult,
    onSecondResult,
  }: {
    action: () => Promise<void>;
    onFirstResult: (result: boolean) => void;
    onSecondResult: (result: boolean) => void;
  }) {
    const confirm = useConfirm();
    return (
      <>
        <button
          type="button"
          onClick={() => {
            void confirm({
              title: 'First request',
              message: 'First message',
              confirmLabel: 'Run first',
              action,
            }).then(onFirstResult);
          }}
        >
          Open first
        </button>
        <button
          type="button"
          onClick={() => {
            void confirm({ title: 'Replacement request', message: 'Replacement message' }).then(
              onSecondResult,
            );
          }}
        >
          Open replacement
        </button>
      </>
    );
  }

  it('ignores a stale async success after a replacement confirmation opens', async () => {
    const user = userEvent.setup();
    let resolveAction: (() => void) | undefined;
    const action = () => new Promise<void>((resolve) => (resolveAction = resolve));
    const onFirstResult = vi.fn();
    const onSecondResult = vi.fn();
    renderWithProviders(
      <ReplacementHarness
        action={action}
        onFirstResult={onFirstResult}
        onSecondResult={onSecondResult}
      />,
      { language: 'en' },
    );

    await user.click(screen.getByRole('button', { name: 'Open first' }));
    await user.click(screen.getByRole('button', { name: 'Run first' }));
    await user.click(screen.getByRole('button', { name: 'Open replacement' }));
    expect(onFirstResult).toHaveBeenCalledWith(false);
    expect(screen.getByRole('dialog')).toHaveAccessibleName('Replacement request');

    await act(async () => resolveAction?.());
    expect(screen.getByRole('dialog')).toHaveAccessibleName('Replacement request');
    expect(onSecondResult).not.toHaveBeenCalled();
  });

  it('ignores a stale async rejection after a replacement confirmation opens', async () => {
    const user = userEvent.setup();
    let rejectAction: ((error: Error) => void) | undefined;
    const action = () => new Promise<void>((_resolve, reject) => (rejectAction = reject));
    renderWithProviders(
      <ReplacementHarness action={action} onFirstResult={vi.fn()} onSecondResult={vi.fn()} />,
      { language: 'en' },
    );

    await user.click(screen.getByRole('button', { name: 'Open first' }));
    await user.click(screen.getByRole('button', { name: 'Run first' }));
    await user.click(screen.getByRole('button', { name: 'Open replacement' }));
    await act(async () => rejectAction?.(new Error('stale failure')));

    expect(screen.getByRole('dialog')).toHaveAccessibleName('Replacement request');
    expect(screen.queryByText('stale failure')).not.toBeInTheDocument();
  });

  it('settles false on unmount and ignores a later async rejection', async () => {
    const user = userEvent.setup();
    let rejectAction: ((error: Error) => void) | undefined;
    const action = () => new Promise<void>((_resolve, reject) => (rejectAction = reject));
    const onResult = vi.fn();
    const messageRead = vi.fn(() => 'unmounted failure');
    const staleError = new Error();
    Object.defineProperty(staleError, 'message', { configurable: true, get: messageRead });
    const view = renderWithProviders(
      <ReplacementHarness action={action} onFirstResult={onResult} onSecondResult={vi.fn()} />,
      { language: 'en' },
    );

    await user.click(screen.getByRole('button', { name: 'Open first' }));
    await user.click(screen.getByRole('button', { name: 'Run first' }));
    view.unmount();
    await waitFor(() => expect(onResult).toHaveBeenCalledWith(false));
    await act(async () => rejectAction?.(staleError));

    expect(onResult).toHaveBeenCalledTimes(1);
    expect(messageRead).not.toHaveBeenCalled();
  });
});

describe('ToastProvider', () => {
  function ToastHarness() {
    const { pushToast } = useToast();
    return (
      <button
        type="button"
        onClick={() => pushToast({ kind: 'success', title: 'Saved', message: 'Applied' })}
      >
        Notify
      </button>
    );
  }

  it('announces and automatically removes feedback', async () => {
    vi.useFakeTimers();
    renderWithProviders(<ToastHarness />, { language: 'en' });
    fireEvent.click(screen.getByRole('button', { name: 'Notify' }));
    expect(screen.getByRole('status')).toHaveTextContent('Saved');
    await act(async () => vi.advanceTimersByTimeAsync(4_200));
    expect(screen.queryByText('Saved')).not.toBeInTheDocument();
  });
});

describe('UploadZone', () => {
  it('accepts matching dropped files and filters rejected types', () => {
    const onFiles = vi.fn();
    renderWithProviders(
      <UploadZone label="Firmware" accept=".bin,image/*" multiple onFiles={onFiles} />,
      { language: 'en' },
    );
    const zone = screen.getByRole('button', { name: 'Firmware' });
    const firmware = new File(['fw'], 'gateway.bin', { type: 'application/octet-stream' });
    const image = new File(['png'], 'diagram.png', { type: 'image/png' });
    const text = new File(['no'], 'notes.txt', { type: 'text/plain' });
    fireEvent.drop(zone, {
      dataTransfer: { files: [firmware, image, text] },
    });
    expect(onFiles).toHaveBeenCalledWith([firmware, image]);
  });

  it('opens the file picker from keyboard activation', () => {
    const onFiles = vi.fn();
    const view = renderWithProviders(<UploadZone label="Choose files" onFiles={onFiles} />, {
      language: 'en',
    });
    const zone = screen.getByRole('button', { name: 'Choose files' });
    const input = within(view.container).getByTestId('upload-input');
    const click = vi.spyOn(input, 'click');
    fireEvent.keyDown(zone, { key: 'Enter' });
    fireEvent.keyDown(zone, { key: ' ' });
    expect(click).toHaveBeenCalledTimes(2);
  });

  it('opens the file picker from a pointer click', () => {
    const view = renderWithProviders(<UploadZone label="Choose files" onFiles={vi.fn()} />, {
      language: 'en',
    });
    const input = within(view.container).getByTestId('upload-input');
    const click = vi.spyOn(input, 'click');
    fireEvent.click(screen.getByRole('button', { name: 'Choose files' }));
    expect(click).toHaveBeenCalledOnce();
  });

  it('delivers files selected by the native input', () => {
    const onFiles = vi.fn();
    const view = renderWithProviders(<UploadZone label="Choose files" onFiles={onFiles} />, {
      language: 'en',
    });
    const input = within(view.container).getByTestId('upload-input');
    const firmware = new File(['fw'], 'gateway.bin', { type: 'application/octet-stream' });
    fireEvent.change(input, { target: { files: [firmware] } });
    expect(onFiles).toHaveBeenCalledWith([firmware]);
    expect(input).toHaveValue('');
  });

  it('uses the typed upload label in all four languages when no label is supplied', () => {
    for (const language of LANGUAGES) {
      const view = renderWithProviders(<UploadZone onFiles={vi.fn()} />, { language });
      expect(
        within(view.container).getByRole('button', {
          name: catalogs[language]['upload.label'],
        }),
      ).toBeInTheDocument();
      view.unmount();
    }
  });
});
