# GD6 Web 控制台

[简体中文](./README.md) | [English](./README.en.md) | [返回项目导航 / Project navigation](../README.md)

## Windows 本地验证

在仓库根目录使用 PowerShell 运行：

```powershell
npm.cmd --prefix frontend test
npm.cmd --prefix frontend run typecheck
npm.cmd --prefix frontend run build
npm.cmd --prefix frontend run test:e2e
```

开发预览可运行 `npm.cmd --prefix frontend run dev -- --host 127.0.0.1 --port 4173`，然后访问 `http://127.0.0.1:4173`。Playwright 的 API fixture 只拦截测试中的 `/api/` 请求，生产代码没有 mock 分支。

4G UART 运行波特率由固件 Kconfig 固定为 921600（启动阶段先 115200 再爬升），不属于 REST 或控制台配置项。

## 页面路由

控制台包含 12 个 hash 路由：

- `#/overview`：概览
- `#/lns`：LoRaWAN NS
- `#/radio`：无线参数
- `#/netstatus`：网络状态
- `#/ethernet`：有线网口
- `#/wifi`：Wi-Fi
- `#/cellular`：蜂窝网络
- `#/logs`：系统日志
- `#/firmware`：固件升级
- `#/files`：文件系统
- `#/users`：用户管理
- `#/remote`：远程配置

## 固件部署契约

`npm.cmd --prefix frontend run build` 会清空并重建 `data/web`。部署目录必须只包含 `index.html`、`app.js`、`style.css` 三个文件，每个文件均小于 1 MiB；HTML 只引用一个 `/app.js` script 和一个 `/style.css` stylesheet，不携带查询参数。

覆盖设备上的 `web/` 文件后，请在浏览器按 `Ctrl+F5` 强制刷新，避免旧 HTML、JavaScript 或 CSS 缓存造成版本混用。

## 真实设备验收

自动化浏览器测试不等于 GD6 真机验收。没有连接 GD6 真机时，以下项目仍待验证：真实密码登录与 `/api/status` 轮询、一次无害配置保存/恢复、一次 `web/` 目录外的测试文件上传，以及仅使用已批准固件镜像的 OTA 上传和重启回退流程。
