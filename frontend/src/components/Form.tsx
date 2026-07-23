import {
  cloneElement,
  type AriaAttributes,
  type ChangeEvent,
  type HTMLAttributes,
  type ReactElement,
  type ReactNode,
} from 'react';

interface DescribedControlProps {
  id?: string;
  'aria-describedby'?: string;
  'aria-invalid'?: AriaAttributes['aria-invalid'];
  'aria-required'?: AriaAttributes['aria-required'];
}

export interface FieldProps {
  id: string;
  label: ReactNode;
  children: ReactElement<DescribedControlProps>;
  hint?: ReactNode;
  error?: ReactNode;
  required?: boolean;
  className?: string;
}

export function Field({
  id,
  label,
  children,
  hint,
  error,
  required = false,
  className = '',
}: FieldProps) {
  const hintId = hint ? `${id}-hint` : undefined;
  const errorId = error ? `${id}-error` : undefined;
  const describedBy = [children.props['aria-describedby'], hintId, errorId]
    .filter(Boolean)
    .join(' ') || undefined;
  const control = cloneElement(children, {
    id,
    'aria-describedby': describedBy,
    'aria-invalid': error ? true : children.props['aria-invalid'],
    'aria-required': required ? true : children.props['aria-required'],
  });

  return (
    <div className={['field', className].filter(Boolean).join(' ')}>
      <label htmlFor={id} className={required ? 'required' : undefined}>
        {label}
      </label>
      {control}
      {hint ? (
        <div className="field-hint" id={hintId}>
          {hint}
        </div>
      ) : null}
      {error ? (
        <div className="field-error" id={errorId} role="alert">
          {error}
        </div>
      ) : null}
    </div>
  );
}

export interface SwitchProps {
  checked: boolean;
  onChange: (checked: boolean) => void;
  label?: ReactNode;
  id?: string;
  name?: string;
  disabled?: boolean;
  className?: string;
  'aria-label'?: string;
}

export function Switch({
  checked,
  onChange,
  label,
  id,
  name,
  disabled = false,
  className = '',
  'aria-label': ariaLabel,
}: SwitchProps) {
  const checkbox = (
    <input
      id={id}
      name={name}
      type="checkbox"
      checked={checked}
      disabled={disabled}
      aria-label={label ? undefined : ariaLabel}
      onChange={(event: ChangeEvent<HTMLInputElement>) => onChange(event.currentTarget.checked)}
    />
  );

  return (
    <label className={['switch', className].filter(Boolean).join(' ')}>
      {checkbox}
      <span className="switch-slider" aria-hidden="true" />
      {label ? <span className="switch-label">{label}</span> : null}
    </label>
  );
}

export type CardProps = Omit<HTMLAttributes<HTMLElement>, 'title'> & {
  title?: ReactNode;
  subtitle?: ReactNode;
  actions?: ReactNode;
  children: ReactNode;
};

export function Card({ title, subtitle, actions, children, className = '', ...props }: CardProps) {
  return (
    <section className={['card', className].filter(Boolean).join(' ')} {...props}>
      {title || subtitle || actions ? (
        <header className="card-header">
          <div>
            {title ? <h2>{title}</h2> : null}
            {subtitle ? <p>{subtitle}</p> : null}
          </div>
          {actions ? <div className="card-actions">{actions}</div> : null}
        </header>
      ) : null}
      <div className="card-body">{children}</div>
    </section>
  );
}

export function FormGrid({ className = '', ...props }: HTMLAttributes<HTMLDivElement>) {
  return <div className={['form-grid', className].filter(Boolean).join(' ')} {...props} />;
}

export function InfoGrid({ className = '', ...props }: HTMLAttributes<HTMLDListElement>) {
  return <dl className={['info-grid', className].filter(Boolean).join(' ')} {...props} />;
}

export interface InfoItemProps {
  label: ReactNode;
  value: ReactNode;
  className?: string;
}

export function InfoItem({ label, value, className = '' }: InfoItemProps) {
  return (
    <div className={['info-item', className].filter(Boolean).join(' ')}>
      <dt>{label}</dt>
      <dd>{value}</dd>
    </div>
  );
}

export type StatusKind = 'success' | 'warning' | 'error' | 'neutral' | 'info';

export interface StatusPillProps {
  kind?: StatusKind;
  children: ReactNode;
  className?: string;
}

export function StatusPill({ kind = 'neutral', children, className = '' }: StatusPillProps) {
  return (
    <span className={['status-pill', `status-pill-${kind}`, className].filter(Boolean).join(' ')}>
      {children}
    </span>
  );
}
