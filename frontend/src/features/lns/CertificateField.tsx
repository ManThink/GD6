import { useRef, useState } from 'react';

import { useApi } from '../../api/context';
import type { CertKind } from '../../api/types';
import { useConfirm } from '../../components/Dialog';
import { StatusPill } from '../../components/Form';
import { Icon } from '../../components/Icon';
import { useToast } from '../../components/Toast';
import { UploadZone } from '../../components/UploadZone';
import { useI18n } from '../../i18n/I18nProvider';

const MAX_CERTIFICATE_BYTES = 16 * 1024;

interface CertificateFieldCommonProps {
  kind: CertKind;
  label: string;
  present: boolean;
  busy?: boolean;
  onChanged?: (kind: CertKind, present: boolean) => void;
}

export type CertificateFieldProps = CertificateFieldCommonProps & (
  | { scope: 'bridge' }
  | { scope: 'remote' }
);

function errorText(error: unknown): string {
  return error instanceof Error && error.message ? error.message : String(error);
}

export function CertificateField({ scope, kind, label, present, busy = false, onChanged }: CertificateFieldProps) {
  const api = useApi();
  const confirm = useConfirm();
  const { pushToast } = useToast();
  const { t } = useI18n();
  const lock = useRef(false);
  const [working, setWorking] = useState(false);
  const disabled = busy || working;

  const upload = async (file: File) => {
    if (lock.current || disabled) return;
    if (file.size > MAX_CERTIFICATE_BYTES) {
      pushToast({ kind: 'error', title: t('lns.certificateTooLarge'), message: t('validation.certificateTooLarge') });
      return;
    }
    lock.current = true;
    setWorking(true);
    try {
      const putCertificate = scope === 'bridge' ? api.bridgeCertPut : api.remoteCertPut;
      await putCertificate(kind, await file.arrayBuffer());
      onChanged?.(kind, true);
      pushToast({ kind: 'success', title: t('lns.certificateUploaded'), message: file.name });
    } catch (error: unknown) {
      pushToast({ kind: 'error', title: t('lns.certificateUploadFailed'), message: errorText(error) });
    } finally {
      lock.current = false;
      setWorking(false);
    }
  };

  const remove = async () => {
    if (lock.current || disabled) return;
    lock.current = true;
    const accepted = await confirm({
      title: t('lns.deleteCertificateTitle'),
      message: t('lns.deleteCertificateMessage'),
      confirmLabel: t('common.actions.delete'),
      kind: 'danger',
    });
    if (!accepted) {
      lock.current = false;
      return;
    }
    setWorking(true);
    try {
      const deleteCertificate = scope === 'bridge' ? api.bridgeCertDelete : api.remoteCertDelete;
      await deleteCertificate(kind);
      onChanged?.(kind, false);
      pushToast({ kind: 'success', title: t('lns.certificateDeleted') });
    } catch (error: unknown) {
      pushToast({ kind: 'error', title: t('lns.certificateDeleteFailed'), message: errorText(error) });
    } finally {
      lock.current = false;
      setWorking(false);
    }
  };

  return (
    <div className="field lns-certificate-field" role="group" aria-label={label} aria-busy={working || undefined}>
      <span className="lns-field-label">{label}</span>
      <div className="gd-inline lns-certificate-controls">
        <StatusPill kind={present ? 'success' : 'neutral'}>{t(present ? 'lns.configured' : 'lns.notConfigured')}</StatusPill>
        <UploadZone
          className="gd-certdrop"
          accept=".pem,.crt,.key,text/plain"
          disabled={disabled}
          label={working ? t('lns.certificateWorking') : t('lns.certificateDrop')}
          onFiles={(files) => { const file = files[0]; if (file) void upload(file); }}
        />
        {present ? (
          <button className="wc-btn danger sm" type="button" disabled={disabled} onClick={() => void remove()}>
            <Icon name="alert" />{t('common.actions.delete')}
          </button>
        ) : null}
      </div>
    </div>
  );
}
