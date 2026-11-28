# Lockfan’s E-Paper Dashboard

[中文](README.md)

I built a 7.5-inch e-paper display for my desk. It shows the time, weather, to-dos and how long my 3D print has left. Drag widgets around in your browser to change the layout. Put a photo on it and lift it off the magnetic dock. The picture stays even with the power off.

![The dashboard on my desk showing weather, tasks and print progress](docs/images/dashboard-device.jpg)

## Before you fork

Original source code in this repository is licensed under [PolyForm Noncommercial 1.0.0](https://polyformproject.org/licenses/noncommercial/1.0.0), which permits noncommercial use, modification, and distribution. Third-party code, components, and fonts retain their own licenses.

I won’t maintain this release or accept PRs. I’ll only reply to issues about bugs that make it unusable. Want another feature? Fork it and vibe-code your own.

## Standalone self-hosted edition

Build the firmware with ESP-IDF and flash it over USB. Follow the steps below to host the web interface and data services.

## Short on time? Flash Plus from your browser

Once the hardware is assembled, plug it in over USB. My website handles flashing, Wi-Fi setup and widget selection. There’s no server to host.

Plus uses four shades of gray to smooth the edges of letters while keeping the center of each stroke dark and crisp. Future over-the-air (OTA) updates will bring more widgets and AI features.

[See how the web-flash version differs](https://ink.lockfan.im/plus-en.html?lang=en)

## Parts list and case model

[Download the Standalone parts list and case models on MakerWorld](https://makerworld.com/zh/models/3696287)

## What you need for DIY

- An always-on computer, NAS or server. Docker or Node.js 24 runs the web interface and data service.
- Credentials for the widgets you use. Weather needs a QWeather host and key. Gmail needs a Google OAuth client ID and secret. Codex needs the matching OAuth client ID and your own `auth.json`. Just using the clock, calendar or photos? Skip this part.

## Run the web interface

Run `cp .env.example .env` and fill in what you need.

| For | Setting |
| --- | --- |
| Device connection | Set `MSP_DEVICE_PROVIDER_ORIGIN` to an address the ESP can reach. For HTTP on a trusted LAN, set `MSP_PROVIDER_DEV_HTTP=1`. HTTP sends tokens in plain text. |
| Web address | Set `MSP_PUBLIC_ORIGIN` to your full HTTPS origin, e.g. `https://ink.example.com`. |
| Weather | Set `MSP_QWEATHER_API_HOST` and `MSP_QWEATHER_API_KEY` to your QWeather host and key. |
| Codex usage | Set `MSP_CODEX_OAUTH_CLIENT_ID` to the OAuth client ID used to sign in. Import `auth.json` in the widget settings. |
| Gmail unread count | Set `MSP_GMAIL_OAUTH_CLIENT_ID` and `MSP_GMAIL_OAUTH_CLIENT_SECRET` to your Google OAuth credentials. Use the `gmail.labels` scope. For your own domain, register `https://your-domain/gmail/oauth/callback` with Google and set `MSP_GMAIL_OAUTH_REDIRECT_URI` to the same URL. |

**Docker**

```sh
docker build -t moshuiping-diy .
docker run -d --name moshuiping-diy --restart unless-stopped --env-file .env -p 8081:8081 moshuiping-diy
```

Recreate the container after editing `.env`. For a local Gmail callback, set `MSP_GMAIL_OAUTH_DOCKER_LOCAL=1` and sign in from a browser on the Docker host.

**Node.js 24** — Run `npm ci`, then `npm run serve:phone`. Next time, run `npm start`.

## Build and flash the firmware

Run these commands in Bash from the repository root.

```sh
git clone --branch v5.5.5 --recursive https://github.com/espressif/esp-idf.git .tools/esp-idf
export IDF_TOOLS_PATH="$PWD/.tools/idf-tools"
./.tools/esp-idf/install.sh esp32s3
. ./.tools/esp-idf/export.sh
python tools/apply-idf-patches.py
idf.py -C firmware build
```

If the device already has settings or photos you want to keep, back them up first. Connect it over USB, replace `PORT` with its serial port and run `idf.py -C firmware -p PORT flash`. This writes the partition table, firmware and fonts together.

## First connection

Use Chrome or Edge with Web Bluetooth on a computer with Bluetooth. Open `http://localhost:8081` if the service runs on that computer. For a NAS, open your HTTPS domain instead.

Click **Connect**, pick the device starting with `MSP_`, pair it and set up Wi-Fi. Open **Dashboard Settings** to add widgets, drag them into place and save. To show a photo, choose **Static Image** on the home page.
