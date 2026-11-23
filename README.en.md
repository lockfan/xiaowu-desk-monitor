# Xiaowu Desk Monitor · 1.0

[简体中文](README.md)

This is a 7.5-inch e-paper display you can build yourself. Set it on your desk for a quick look at the time, today’s tasks, or the layer your printer is working on. To change what you see, drag the widgets around in the browser.

| On the magnetic base | On the fridge |
| --- | --- |
| ![E-paper display on its magnetic base showing the dashboard](docs/images/desk-mode.png) | ![The detached display on a fridge door showing a photo](docs/images/fridge-mode.png) |
| **Desk monitor.** Snap the screen onto the base for power and updates. Keep whatever you’re following in sight. | **Fridge magnet.** Load a photo, lift the screen off the base, and stick it to the fridge. E-paper holds the image without power. Put it back on the base whenever you want to change the picture. |

## How I built it

The first time I saw a 10.85-inch e-paper dashboard, I thought it was so cool that I wanted to build one. Then I started shopping for parts. Several were out of stock wherever I looked, the screen was bigger than I wanted on my desk, and adding a Raspberry Pi pushed the cost up. I’ve always liked working with ESP32 boards, so I tried pairing one with a 7.5-inch screen and building something I’d want on my own desk. The project that got me started was [czuryk’s 10.85-inch e-paper dashboard](https://github.com/czuryk/Waveshare-ePaper-10.85-dashboard).

The screen was the first thing that stumped me. I burned out an ESP board while debugging the display’s BUSY signal. We spent a long time checking the wiring and adapter board and running refresh after refresh to narrow it down. Putting a resistor in series on the BUSY line got that setup through repeated refreshes reliably.

I also spent a lot of time on type. I drew my own dot-matrix digits for the clock and tweaked the size and position of the colon. The big temperature and the little hourly numbers needed their own adjustments. Two-digit dates ran together on the screen, so I put two pixels between them. Even where an English quote wrapped, and how close it sat to the author’s name, needed a closer look. Text that looks fine in a browser can look different on e-paper. A couple of pixels can matter.

As I added widgets, I started hitting stack overflows and running out of the ESP’s internal RAM. A widget could work fine on its own and still tip the board into a reboot when the others were running. I went back through the tasks to see what each one was using, shared more of the background work, and moved larger buffers out of internal RAM where I could. It took several rounds of tuning and rewrites to get the widgets running together on the same ESP32.

I like being able to make those little choices myself, and I wanted other makers to be able to do the same. If you’re tempted to build one, grab the code and order the display and the board. Once browser-flashing access codes are available, you’ll be able to use one with the same hardware.

## Build one yourself

You’ll need a Good Display GDEY075T7, an ESP32-S3 development board, and a little soldering know-how. Print the case and put the display and magnetic base together yourself. Pick a board with 16 MB of flash and Octal PSRAM, and have a matching display adapter and a USB data cable handy.

### 3D-printable models

| Site | Download |
| --- | --- |
| MakerWorld China | Link to be added |
| MakerWorld International | Link to be added |

## What you can show

![Example dashboard layout with sample data](docs/images/dashboard-en.png)

The dashboard is black and white at 800 × 480. Drag widgets where you want them. Photos and the night screensaver use four shades of gray.

| Widget | What it shows |
| --- | --- |
| Time and date | A digital clock with the time, weekday, and date. Choose your time zone and language. |
| Weather | Current conditions, temperature, and an hourly forecast from QWeather. |
| Today’s tasks | Tasks due today from Todoist or Dida365, with overdue items marked. |
| Anniversaries and countdowns | Days until a birthday or days you’ve been together. When the date gets close, the widget switches to white text on black. |
| Calendar | Shows the current month and highlights today. |
| Chinese almanac | Lunar date, traditional do’s and don’ts, and time-of-day guidance. |
| Bambu printer | Print progress, layers, and time remaining from a supported printer on your local network. |
| AI usage | Codex subscription quota for the 5-hour and 7-day windows. Claude has an authorization and usage preview. |
| Gmail | How many unread emails are in your inbox. The widget leaves the messages themselves in Gmail. |
| Daily quote | A different built-in quote each day, or a rotation of your own lines. |
| Night screensaver | Switches on at the time you set. Choose a built-in image or use your own photo. |

## Install and use

If you like doing it yourself, start by setting up the web console and flashing the ESP. A NAS works well, and so does a computer you can leave on.

**Want to use it as soon as it’s assembled? Get a browser-flashing access code.** Plug it in over USB, flash it in one click, and open the ready-to-use web console. You’ll get sharper text and can install new widgets through online updates. The purchase link is coming soon.

### 1. Web console

Run these commands from the repository root. You’ll need Node.js 24.

```sh
cp .env.example .env
npm ci
npm run serve:phone
```

Open `http://localhost:8081` on the computer running Node to connect over Bluetooth and set up Wi-Fi. The same commands work on a NAS. For Docker, copy `.env.example` to `.env` first, then run these two commands.

```sh
docker build -t moshuiping-diy .
docker run -d --name moshuiping-diy --restart unless-stopped \
  --env-file .env -p 8081:8081 moshuiping-diy
```

The ESP needs to reach Node to update weather, Codex usage, and Gmail. **Your browser can open `localhost`. The ESP uses the local network address of the machine running Node**, such as `http://192.168.1.20:8081`.

Set only what you need in `.env`, then restart Node.

| Setting | What it does and what happens if you leave it blank |
| --- | --- |
| `MSP_DEVICE_PROVIDER_ORIGIN` | Tells the ESP where to find Node. If blank, it falls back to `MSP_PUBLIC_ORIGIN`. If both are blank, a native Node server can select its LAN address from the localhost page when HTTP development is enabled and the ESP has a LAN IP. In Docker, explicitly set a host address reachable by the ESP. |
| `MSP_PUBLIC_ORIGIN` | Sets a custom web address for browser request checks and sign-in callbacks. Leave it blank when testing on `localhost`. |
| `MSP_PROVIDER_DEV_HTTP` | Set it to `1` to allow HTTP requests from the ESP during LAN testing. Otherwise Node rejects those requests. Use it only on a trusted local network because sign-in tokens travel unencrypted over HTTP. |
| `MSP_QWEATHER_API_HOST`, `MSP_QWEATHER_API_KEY` | Enter the API host and key from QWeather. The ESP can’t fetch weather if either is missing. |
| `MSP_CODEX_OAUTH_CLIENT_ID` | Set the OAuth application ID that matches your sign-in credentials, then import your Codex `auth.json` in the browser. Without the ID, token refresh fails and Codex quota won’t stay up to date. |
| `MSP_GMAIL_OAUTH_CLIENT_ID`, `MSP_GMAIL_OAUTH_CLIENT_SECRET` | Enter your OAuth client credentials from Google Cloud. Gmail sign-in or unread count updates won’t work properly if either is missing. To set a custom callback, use `MSP_GMAIL_OAUTH_REDIRECT_URI` and register the same address in Google Cloud. |
| Todoist / Dida365 | Sign in to Todoist or enter your Dida365 token in the tasks widget. Once authorized, the ESP fetches today’s tasks directly. The widget has no tasks to show until it’s authorized. |

### 2. Build and flash the ESP over USB

Wire the display to the board using the instructions on the model page. Before flashing, install ESP-IDF v5.5.5, the version this project uses.

Install Git, Python, and the ESP-IDF system prerequisites. From the repository root, run these commands in Bash.

```sh
git clone --branch v5.5.5 --recursive https://github.com/espressif/esp-idf.git .tools/esp-idf
export IDF_TOOLS_PATH="$PWD/.tools/idf-tools"
./.tools/esp-idf/install.sh esp32s3
. ./.tools/esp-idf/export.sh
python tools/apply-idf-patches.py
idf.py -C firmware -B build/firmware-1.0 build
```

On Windows PowerShell, use `install.ps1` and `export.ps1` with `$env:IDF_TOOLS_PATH` set to the repository’s `.tools/idf-tools` directory. Keep the SDK in `.tools/esp-idf`. [Espressif toolchain guide](https://docs.espressif.com/projects/esp-idf/en/release-v5.5/esp32s3/api-guides/tools/idf-tools.html)

Connect the device and replace `PORT` with its serial port. This flash target writes the application, partition table, and dashboard fonts.

```sh
idf.py -C firmware -B build/firmware-1.0 -p PORT flash
```

Starting with 0.5.347, the dashboard uses a new 1bpp font archive. Use the full flash target above to update the application and fonts together. Updating the application alone leaves the old archive in place and prevents dashboard rendering.

**When switching from another firmware or partition layout**, back up anything you want to keep. For a clean installation, run `idf.py -C firmware -B build/firmware-1.0 -p PORT erase-flash` before the flash command. Erasing clears Wi-Fi, pairing, layouts, and saved images.

### 3. Use the web console

1. Open the console in desktop Chrome or Edge with Web Bluetooth. Find the `MSP_` device from the home page or **More → Rebind**. Claim it and configure Wi-Fi in **Network connection**.
2. Open **Dashboard settings** to add and configure widgets and drag them into place. Save when you’re done. Follow the setup prompts for widgets that need a connection, such as weather and tasks.
3. Switch to **Static images** to upload, crop, and show a photo. Configure the night screensaver from dashboard settings.
4. To switch browsers or transfer ownership, hold BOOT for about two seconds while the device is running, then use **Rebind**.

## Source and maintenance

1.0 identifies this source release. The firmware version shown on the device comes from `firmware/CMakeLists.txt`.

The source is available for non-commercial use only. You’re welcome to fork it and develop or modify your own version. This repository does not accept pull requests.

This repository will no longer be maintained after the 1.0 release. I’ll only respond to issues that report critical defects.
