# 小屋先森仪表助手

[English](README.en.md)

我做了块 7.5 英寸的桌面墨水屏，看时间、天气、待办，也能瞄一眼 3D 打印还剩多久。想换布局，就在网页上拖一拖。换上照片，从磁吸底座上拿下来，断电也能留着这张图。

![桌面墨水屏实拍，屏上显示天气、待办和打印进度](docs/images/dashboard-device.jpg)

## 先说好

本仓库的自有源码采用 [PolyForm Noncommercial 1.0.0](https://polyformproject.org/licenses/noncommercial/1.0.0)，允许非商用使用、修改和分发。第三方代码、组件和字体沿用各自的许可。

发布后不再维护，不接 PR，不回 Issue（除非是致命问题）。想加功能，建议自己 fork，然后就可以 vibe coding 了。

## Standalone 自托管版

用 ESP-IDF 编译固件并通过 USB 刷入，再按下面的步骤部署 H5 控制页和数据服务。

## 想省点时间？用 Plus 网页刷机

硬件装好，插上 USB，就能在我的网站上刷固件、配 Wi-Fi、选组件，省去自己搭服务器的步骤。

Plus 用四阶灰度平滑字体边缘，再用算法加深笔画中心，字看起来平滑又清楚。后续的新组件和 AI 玩法会通过 OTA 推送。

[看看 Plus 网页刷机版和自托管版有什么区别](https://ink.lockfan.im/plus.html?lang=zh)

## BOM 清单和外壳模型

[去 MakerWorld 下载 Standalone 版 BOM 清单和外壳模型](https://makerworld.com/zh/models/3696287)

## 自己部署，要准备什么？

- 找台能一直开着的电脑、NAS 或服务器，用 Docker 或 Node.js 24 跑 H5 控制页和数据服务。
- 按需准备凭据：看天气要和风天气的 Host 和 Key，看 Gmail 未读数要 Google OAuth 客户端 ID 和密钥，看 Codex 额度要对应的 OAuth 客户端 ID 和自己的 `auth.json`。只用时钟、日历和照片就跳过这步。

## 先把网页跑起来

`cp .env.example .env`，按需填：

| 用途 | 配置 |
| --- | --- |
| 设备连服务 | `MSP_DEVICE_PROVIDER_ORIGIN` 填 ESP 能访问的地址。可信局域网用 HTTP 时设 `MSP_PROVIDER_DEV_HTTP=1`（令牌明文传输）。 |
| 网页域名 | `MSP_PUBLIC_ORIGIN` 填完整 HTTPS 地址。 |
| 和风天气 | `MSP_QWEATHER_API_HOST`、`MSP_QWEATHER_API_KEY` 填和风分配的 Host 和 Key。 |
| Codex 额度 | `MSP_CODEX_OAUTH_CLIENT_ID` 填登录用的 OAuth 客户端 ID，再到组件里导入 `auth.json`。 |
| Gmail 未读数 | `MSP_GMAIL_OAUTH_CLIENT_ID`、`MSP_GMAIL_OAUTH_CLIENT_SECRET` 填 Google OAuth 凭据，权限用 `gmail.labels`。域名部署时，Google 和 `MSP_GMAIL_OAUTH_REDIRECT_URI` 都填 `https://你的域名/gmail/oauth/callback`。 |

**docker**

```sh
docker build -t moshuiping-diy .
docker run -d --name moshuiping-diy --restart unless-stopped --env-file .env -p 8081:8081 moshuiping-diy
```

改过 `.env`，要重建容器才生效。如果在 Docker 主机上用本地回调登录 Gmail，把 `MSP_GMAIL_OAUTH_DOCKER_LOCAL` 设成 `1`，在这台电脑的浏览器里登录。

**用 Node.js 24**，先跑 `npm ci`，再跑 `npm run serve:phone`。下次启动用 `npm start` 就行。

## 再给 ESP 刷固件

执行以下命令

```sh
git clone --branch v5.5.5 --recursive https://github.com/espressif/esp-idf.git .tools/esp-idf
export IDF_TOOLS_PATH="$PWD/.tools/idf-tools"
./.tools/esp-idf/install.sh esp32s3
. ./.tools/esp-idf/export.sh
python tools/apply-idf-patches.py
idf.py -C firmware build
```

插上 USB，把 `PORT` 换成你的串口，运行 `idf.py -C firmware -p PORT flash`。这条命令会一起刷入分区表、固件和字库。旧设备里有想留的配置或图片，先备份。

## 第一次连接

用带蓝牙的电脑和支持 Web Bluetooth 的 Chrome 或 Edge。如果服务跑在这台电脑上，打开 `http://localhost:8081`。如果网页跑在 NAS 上，从电脑访问时用配好的 HTTPS 域名。

点「连接」，选名字以 `MSP_` 开头的蓝牙设备，绑定、配 Wi-Fi。然后进「仪表盘设置」，加组件、拖位置、保存。想放照片，回首页选「静态图片」。
