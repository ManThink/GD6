import { describe, expect, it } from 'vitest';

import { isNtpServer, ntpServersToSave, validateNtpFields } from './validation';

describe('isNtpServer', () => {
  it('接受主机名和 IPv4，拒绝带端口、空格和前导零的地址', () => {
    expect(isNtpServer('ntp.aliyun.com')).toBe(true);
    expect(isNtpServer('pool.ntp.org')).toBe(true);
    expect(isNtpServer('223.5.5.5')).toBe(true);
    expect(isNtpServer('a')).toBe(true);
    expect(isNtpServer('')).toBe(false);
    expect(isNtpServer('ntp.aliyun.com:123')).toBe(false);
    expect(isNtpServer(' ntp.aliyun.com')).toBe(false);
    expect(isNtpServer('-bad.example')).toBe(false);
    expect(isNtpServer('192.168.001.1')).toBe(false);
    expect(isNtpServer('999.1.1.1')).toBe(false);
  });
});

describe('validateNtpFields', () => {
  it('主服务器必填，备用可空，重复地址两边都标出', () => {
    expect(validateNtpFields(['', '', ''])).toEqual({ 0: 'required' });
    expect(validateNtpFields(['ntp.aliyun.com', '', 'pool.ntp.org'])).toEqual({});
    expect(validateNtpFields(['ntp.aliyun.com', 'not a host', ''])).toEqual({ 1: 'invalid' });
    expect(validateNtpFields(['NTP.Aliyun.com', 'ntp.aliyun.com', ''])).toEqual({
      0: 'duplicate',
      1: 'duplicate',
    });
  });

  it('保存时去掉空的备用服务器并保留顺序', () => {
    expect(ntpServersToSave([' ntp.aliyun.com ', '', ' pool.ntp.org '])).toEqual([
      'ntp.aliyun.com',
      'pool.ntp.org',
    ]);
  });
});
