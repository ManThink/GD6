import { describe, expect, it } from 'vitest';

import { passwordStrength, validatePasswordChange } from './password';

describe('passwordStrength', () => {
  it('随长度与字符种类逐步增强', () => {
    expect(passwordStrength('')).toEqual({ score: 0, level: 'empty' });
    expect(passwordStrength('abcdefgh').score).toBeLessThan(passwordStrength('Abcdefgh1').score);
    expect(passwordStrength('Abcdefgh1!23').score).toBeGreaterThan(passwordStrength('Abcdefgh1').score);
  });
});

describe('validatePasswordChange', () => {
  it('要求新密码至少八个字符', () => {
    expect(validatePasswordChange('current-password', 'short', 'short')).toEqual({ next: 'tooShort' });
  });

  it('拒绝两次输入不一致', () => {
    expect(validatePasswordChange('current-password', 'new-password', 'different')).toEqual({ confirm: 'mismatch' });
  });

  it('拒绝新旧密码完全相同', () => {
    expect(validatePasswordChange('same-password', 'same-password', 'same-password')).toEqual({ next: 'unchanged' });
  });
});
