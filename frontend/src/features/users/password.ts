export type PasswordStrengthLevel = 'empty' | 'veryWeak' | 'weak' | 'fair' | 'good' | 'strong' | 'veryStrong';

export interface PasswordStrength {
  score: number;
  level: PasswordStrengthLevel;
}

export type PasswordField = 'current' | 'next' | 'confirm';
export type PasswordValidationError = 'required' | 'tooShort' | 'mismatch' | 'unchanged';
export type PasswordErrors = Partial<Record<PasswordField, PasswordValidationError>>;

const LEVELS: readonly PasswordStrengthLevel[] = ['veryWeak', 'weak', 'fair', 'good', 'strong', 'veryStrong'];

export function passwordStrength(password: string): PasswordStrength {
  if (!password) return { score: 0, level: 'empty' };
  let score = 0;
  if (password.length >= 8) score += 1;
  if (password.length >= 12) score += 1;
  if (/[a-z]/.test(password) && /[A-Z]/.test(password)) score += 1;
  if (/\d/.test(password)) score += 1;
  if (/[^A-Za-z0-9]/.test(password)) score += 1;
  return { score, level: LEVELS[score] ?? 'veryStrong' };
}

export function validatePasswordChange(current: string, next: string, confirm: string): PasswordErrors {
  if (!current) return { current: 'required' };
  if (next.length < 8) return { next: 'tooShort' };
  if (next !== confirm) return { confirm: 'mismatch' };
  if (next === current) return { next: 'unchanged' };
  return {};
}
