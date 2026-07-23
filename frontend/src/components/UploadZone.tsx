import { useRef, useState, type ChangeEvent, type DragEvent, type KeyboardEvent } from 'react';
import { useI18n } from '../i18n/I18nProvider';

export interface UploadZoneProps {
  onFiles: (files: File[]) => void;
  accept?: string;
  multiple?: boolean;
  disabled?: boolean;
  label?: string;
  hint?: string;
  className?: string;
}

function matchesAccept(file: File, accept: string): boolean {
  const rules = accept
    .split(',')
    .map((rule) => rule.trim().toLowerCase())
    .filter(Boolean);
  if (rules.length === 0) return true;
  const name = file.name.toLowerCase();
  const mime = file.type.toLowerCase();
  return rules.some((rule) => {
    if (rule.startsWith('.')) return name.endsWith(rule);
    if (rule.endsWith('/*')) return mime.startsWith(rule.slice(0, -1));
    return mime === rule;
  });
}

export function filterAcceptedFiles(files: Iterable<File>, accept?: string): File[] {
  const list = Array.from(files);
  return accept ? list.filter((file) => matchesAccept(file, accept)) : list;
}

export function UploadZone({
  onFiles,
  accept,
  multiple = false,
  disabled = false,
  label,
  hint,
  className = '',
}: UploadZoneProps) {
  const { t } = useI18n();
  const inputRef = useRef<HTMLInputElement | null>(null);
  const [dragging, setDragging] = useState(false);
  const resolvedLabel = label ?? t('upload.label');

  const submitFiles = (files: Iterable<File>) => {
    if (disabled) return;
    const accepted = filterAcceptedFiles(files, accept);
    const selected = multiple ? accepted : accepted.slice(0, 1);
    if (selected.length > 0) onFiles(selected);
  };

  const openPicker = () => {
    if (!disabled) inputRef.current?.click();
  };

  const onKeyDown = (event: KeyboardEvent<HTMLDivElement>) => {
    if (disabled || (event.key !== 'Enter' && event.key !== ' ')) return;
    event.preventDefault();
    openPicker();
  };

  const onDrop = (event: DragEvent<HTMLDivElement>) => {
    event.preventDefault();
    setDragging(false);
    submitFiles(event.dataTransfer.files);
  };

  const onInputChange = (event: ChangeEvent<HTMLInputElement>) => {
    submitFiles(event.currentTarget.files ?? []);
    event.currentTarget.value = '';
  };

  return (
    <>
      <div
        className={['upload-zone', dragging ? 'is-dragging' : '', className].filter(Boolean).join(' ')}
        role="button"
        tabIndex={disabled ? -1 : 0}
        aria-label={resolvedLabel}
        aria-disabled={disabled}
        onClick={openPicker}
        onKeyDown={onKeyDown}
        onDragEnter={(event) => {
          event.preventDefault();
          if (!disabled) setDragging(true);
        }}
        onDragOver={(event) => event.preventDefault()}
        onDragLeave={(event) => {
          if (!event.currentTarget.contains(event.relatedTarget as Node | null)) setDragging(false);
        }}
        onDrop={onDrop}
      >
        <strong>{resolvedLabel}</strong>
        {hint ? <span>{hint}</span> : null}
      </div>
      <input
        ref={inputRef}
        data-testid="upload-input"
        className="visually-hidden"
        type="file"
        accept={accept}
        multiple={multiple}
        disabled={disabled}
        tabIndex={-1}
        aria-hidden="true"
        onChange={onInputChange}
      />
    </>
  );
}
