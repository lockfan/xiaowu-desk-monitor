# 小屋先森仪表助手 · 1.0

[English](README.en.md)

一块自己做的 7.5 英寸墨水屏，立在桌上，时间、今天的待办、打印机打到第几层，扫一眼就知道。想换布局，在网页上拖组件就行。

| 放在底座上 | 取下来贴冰箱 |
| --- | --- |
| ![墨水屏放在磁吸底座上，显示桌面仪表盘](docs/images/desk-mode.png) | ![取下的墨水屏吸在冰箱门上，显示照片](docs/images/fridge-mode.png) |
| 桌面监控：屏幕吸在底座上，由底座供电，持续刷新你想盯着的信息。 | 磁吸冰箱贴：先换上一张照片，再把屏幕取下来。墨水屏断电后画面也不会消失，吸到冰箱门上就是一张照片。想换图的时候，再放回底座。 |

## 这块屏是怎么做出来的

最早看到 10.85 英寸墨水屏仪表盘的时候，我的反应是：太酷了，我也想做一个。结果一凑零件，好几样都缺货。10.85 英寸放我桌上也偏大，再加上树莓派，成本又高了一截。我本来就更喜欢 ESP32，干脆换个思路，用 ESP32 带一块 7.5 英寸的屏，做一个我自己愿意放在桌上的版本。灵感来自 [czuryk 的 10.85 英寸墨水屏仪表盘](https://github.com/czuryk/Waveshare-ePaper-10.85-dashboard)。

最先卡住我的是屏幕。调 BUSY 信号的时候，烧坏了一块 ESP 开发板。后来来回换线、查转接板、反复刷屏，花了不少时间才一点点缩小范围。最后在 BUSY 信号线上串了一个电阻，再连续刷新测试，这套接法才算稳下来。

字体也调了很久。时钟的数字是我自己做的点阵，冒号的大小和位置都单独调过。天气里，大号温度和逐小时的小数字要分开调。日历里的两位数在屏上会挤在一起，我在中间留了两个像素。一言里的英文从哪儿换行、末行离署名多远，也得单独看。有些字在网页上看着没问题，放到墨水屏上，差两个像素就看得出来。

组件加多以后，开始出现任务栈溢出、片内 RAM 不够用的问题。有时候刚加好一个组件，几个一起跑就重启。我只好回头查每个任务到底占了多少内存，把重复的后台工作合并掉，再给大块数据腾出地方。为了让这些组件能在同一块 ESP32 上一起跑，前后优化了好几轮，不少代码也重写了。

这种能一点点改成自己想要的样子的东西，我挺喜欢，所以把代码也放出来了。如果你看完也想做一台，可以先下载代码，再去买屏幕和开发板。以后授权码开放了，不想折腾的话也可以用网页刷机，硬件是同一套。

## 动手做一个

需要的东西：一块 Good Display GDEY075T7 屏幕，一块 ESP32-S3 开发板，再会一点焊接。外壳可以自己打印，屏幕接线和磁吸底座也自己装。开发板要选 16 MB Flash、带 Octal PSRAM 的版本，另外还需要配套的屏幕转接板，和一根能传数据的 USB 线。

### 外壳模型

| 站点 | 下载地址 |
| --- | --- |
| MakerWorld 中国站 | 待补链接 |
| MakerWorld 国际站 | 待补链接 |

## 能放些什么

![仪表盘布局示意，数据为样例](docs/images/dashboard-zh.png)

仪表盘是 800 × 480 的黑白画面，组件位置可以随便拖。照片和夜间屏保支持四阶灰度。

| 组件 | 显示内容 |
| --- | --- |
| 时间日期 | 电子钟样式，显示时间、星期和日期。时区和语言可以自己选。 |
| 天气 | 当前天气、气温和逐小时预报，数据来自和风天气。 |
| 今日待办 | 显示 Todoist 或滴答清单里今天的事项，逾期的会标出来。 |
| 纪念日与倒计时 | 距离生日还有几天，或者在一起多少天。快到日子时会变成黑底白字提醒。 |
| 日历 | 显示当月月历，标出今天。 |
| 黄历 | 农历日期、宜忌和时辰信息。 |
| Bambu 打印机 | 查看局域网内打印机的进度、层数和剩余时间。 |
| AI 用量 | Codex 的 5 小时和 7 天订阅额度。Claude 支持授权，并提供用量预览。 |
| Gmail | 显示收件箱的未读数量。网页和屏幕都不会显示邮件正文。 |
| 一言 | 每天换一句内置语录，也可以轮换自己写的句子。 |
| 夜间屏保 | 到设定时间自动换成屏保，可用内置图片或自己的照片。 |

## 安装与使用

想自己折腾的，从搭网页、刷 ESP 开始。有 NAS 就用 NAS，没有的话，一台常开的电脑也行。

**想装好就用？选网页刷机授权码。** 插上 USB，一键刷入，直接用配好的网页控制。字体更细腻，后续新增组件可在线更新。购买入口待上线。

### 1. 网页端

在仓库根目录运行。需要 Node.js 24。

```sh
cp .env.example .env
npm ci
npm run serve:phone
```

在运行 Node 的电脑上打开 `http://localhost:8081`，就能连蓝牙、给设备配网。NAS 上也能这么跑。想用 Docker，先复制 `.env`，再运行下面两条命令。

```sh
docker build -t moshuiping-diy .
docker run -d --name moshuiping-diy --restart unless-stopped \
  --env-file .env -p 8081:8081 moshuiping-diy
```

天气、Codex 和 Gmail 要由 ESP 找到 Node 才能更新。浏览器可以打开 `localhost`。**ESP 要访问运行 Node 的机器的局域网地址**，例如 `http://192.168.1.20:8081`。

在 `.env` 里按需填。改完后重启 Node。

| 配置 | 作用和留空影响 |
| --- | --- |
| `MSP_DEVICE_PROVIDER_ORIGIN` | 告诉 ESP 去哪里找 Node。留空会用 `MSP_PUBLIC_ORIGIN`。两项都空时，直接运行的 Node 可在 localhost 页面、开启 HTTP 联调且 ESP 已取得局域网地址后自动选路。Docker 请显式填写 ESP 可访问的宿主机地址。 |
| `MSP_PUBLIC_ORIGIN` | 自定义网页访问地址，供浏览器请求校验和授权回调使用。本机用 `localhost` 测试可留空。 |
| `MSP_PROVIDER_DEV_HTTP` | 局域网 HTTP 联调设为 `1`，否则 Node 会拒绝 ESP 的 HTTP 中转请求。只在可信局域网使用，登录令牌会明文传输。 |
| `MSP_QWEATHER_API_HOST`、`MSP_QWEATHER_API_KEY` | 填和风天气申请的 Host 和 Key。缺任一项，ESP 无法获取天气。 |
| `MSP_CODEX_OAUTH_CLIENT_ID` | 填与登录凭据匹配的 OAuth 应用 ID，再在网页导入 Codex 的 `auth.json`。留空时无法刷新令牌，Codex 额度无法正常更新。 |
| `MSP_GMAIL_OAUTH_CLIENT_ID`、`MSP_GMAIL_OAUTH_CLIENT_SECRET` | 填 Google Cloud 的 OAuth 客户端凭据。缺任一项，Gmail 授权或未读数更新无法正常完成。自定义回调用 `MSP_GMAIL_OAUTH_REDIRECT_URI`，地址须与 Google Cloud 登记的一致。 |
| Todoist / 滴答清单 | 在待办组件里登录 Todoist 或填滴答清单令牌。授权后 ESP 直接拉当天事项。未授权就没有待办数据。 |

### 2. 编译并通过 USB 刷入 ESP

按模型页面的接线说明，把屏和开发板接好。刷之前先装 ESP-IDF，本项目用的是 v5.5.5。

在仓库根目录安装 SDK 和工具，需要 Git、Python，以及 ESP-IDF 的系统依赖。下面的命令用于 Bash。

```sh
git clone --branch v5.5.5 --recursive https://github.com/espressif/esp-idf.git .tools/esp-idf
export IDF_TOOLS_PATH="$PWD/.tools/idf-tools"
./.tools/esp-idf/install.sh esp32s3
. ./.tools/esp-idf/export.sh
python tools/apply-idf-patches.py
idf.py -C firmware -B build/firmware-1.0 build
```

Windows PowerShell 里用 `install.ps1` 和 `export.ps1`，先把 `$env:IDF_TOOLS_PATH` 设成仓库下的 `.tools/idf-tools`，SDK 还是放在 `.tools/esp-idf`。[Espressif 工具链说明](https://docs.espressif.com/projects/esp-idf/en/release-v5.5/esp32s3/api-guides/tools/idf-tools.html)

连上设备，把 `PORT` 换成实际的串口。普通刷入会写入应用、分区表和仪表盘字体。

```sh
idf.py -C firmware -B build/firmware-1.0 -p PORT flash
```

从 0.5.347 起，仪表盘使用新的 1bpp 字库。升级时用上面的完整刷写目标同时写入应用和字库。仅更新应用会因旧字库校验失败而无法绘制仪表盘。

**如果是从其他固件或分区布局迁移过来的**，先把要保留的资料备份好。只有确定要全新安装，才在上面的刷入命令之前运行 `idf.py -C firmware -B build/firmware-1.0 -p PORT erase-flash`。擦除会清掉 Wi-Fi、绑定、布局和图库。

### 3. 用网页控制

1. 用支持 Web Bluetooth 的桌面版 Chrome 或 Edge 打开控制台，在首页或「更多 → 重新绑定」里搜索 `MSP_` 开头的设备。第一次认领之后，到「网络连接」里配置 Wi-Fi。
2. 进「仪表盘设置」，选组件、填配置、拖布局，弄好就保存。天气、待办这类要联网的组件，得先按页面提示配好。
3. 在首页切到「静态图片」，可以上传、裁剪并显示照片。夜间屏保也能在仪表盘设置里配。
4. 换浏览器或者换主人时，设备正常启动后长按 BOOT 约 2 秒，再走「重新绑定」。

## 源码与维护

1.0 是这次源码发布的版本名，设备上显示的固件版本以 `firmware/CMakeLists.txt` 为准。

本仓库公开源码，仅供非商用。欢迎 fork 后自行开发和修改。本仓库不接收合并请求。

1.0 发布后不再维护这个仓库。Issue 只回复致命缺陷。
