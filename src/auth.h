#pragma once

#include <stdbool.h>
#include <stddef.h>
#include "esp_err.h"

/* Token 是 32 字节随机数的 hex 串：64 字符 + NUL。调用方缓冲应 >= 65。 */
#define AUTH_TOKEN_BUF_LEN 65

/* 进程启动时调用：打开 NVS、建立 token mutex。须在 nvs_flash_init() 之后。 */
esp_err_t auth_init(void);

/* 比对明文密码：无 NVS 记录时回退到固定默认密码。 */
bool auth_verify_password(const char *password);

/* 设新密码（>=8 位）：生成新 salt + SHA256 写入 NVS。 */
esp_err_t auth_set_password(const char *new_password);

/* NVS 中尚无密码哈希（仍用出厂默认）时返回 true。 */
bool auth_is_using_default(void);

/* 登录成功后签发 token，写入 out（容量 out_sz）。 */
esp_err_t auth_issue_token(char *out, size_t out_sz);

/* 校验 token 是否有效；命中则滑动续期。 */
bool auth_check_token(const char *token);

/* 失效指定 token（登出）。 */
void auth_revoke_token(const char *token);
