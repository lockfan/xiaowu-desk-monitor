export type UiLanguage = 'zh' | 'en';

const ENGLISH: Record<string, string> = {
  '此浏览器已授权的底座': 'Docks authorized in this browser',
  '当前手动事项来源': 'Current manual task source',
  'Todoist 授权': 'Todoist authorization',
  'Gmail 未读数 1×1 黑白屏幕预览': 'Gmail unread count · 1×1 monochrome preview',
  '例如 America/Los_Angeles': 'e.g. America/Los_Angeles',
  '0 / 80 UTF-8 字节': '0 / 80 UTF-8 bytes',
  '最多添加 5 条；保存后由设备保存并运行。': 'Add up to five quotes. The device stores and displays them after saving.',
  '一言组件按2×1屏幕区域等比显示': 'Daily Quote widget · 2×1 preview',
  '三列自由布局': 'Three-column layout',
  '从设备图库读回的图片': 'Image retrieved from the device gallery',
  '将组件拖到此处移除': 'Drag widget here to remove it',
  '开启或关闭夜间屏保': 'Toggle night screensaver',
  '屏保图片放大预览': 'Enlarged screensaver image',
  '今日待办 1×2 黑白屏幕预览': 'Today’s Tasks · 1×2 monochrome preview',
  '时间日期组件按1×2屏幕区域等比显示': 'Time and Date widget · 1×2 preview',
  '农历黄历 1×2 中文屏幕预览': 'Chinese Almanac · 1×2 preview in Chinese',
  '天气组件按1×3屏幕区域等比显示': 'Weather widget · 1×3 preview',
  '日历组件屏幕效果预览': 'Calendar widget preview',
  'Bambu 打印机状态，读取 ESP 缓存': 'Bambu printer status from the ESP cache',
  '组件设置和布局由 ESP 配置事务统一保存；读回只读取配置，不触发上游请求或屏幕刷新。': 'The ESP saves widget settings and layout together. Reading them back only retrieves settings.',
  '当前固件未通告 SOCKS5 配置能力，请先升级固件。': 'Update the firmware to configure SOCKS5.',
  '开启 SOCKS5 代理': 'Enable SOCKS5 Proxy',
  '服务器地址': 'Server Address',
  '例如 192.168.1.10': 'e.g. 192.168.1.10',
  '端口': 'Port',
  '账户': 'Username',
  '密码': 'Password',
  '仅代理公网 TCP（IPv6 需双栈映射）；局域网（含 Bambu）、DNS、SNTP 和其他 UDP 直连。代理连接失败不回退直连；账户密码在 ESP 与代理间未加密，请仅连接可信代理。': 'Only public TCP traffic uses the proxy. IPv6 requires dual-stack mapping. LAN traffic, including Bambu, plus DNS, SNTP and other UDP traffic connect directly. Failed proxy connections stay blocked. Use a trusted proxy because credentials travel unencrypted from the ESP to the proxy.',
  '生成一张当前浏览器布局的屏幕图片。发送会保存到设备图片库并执行一次全屏刷新。': 'Generate an image from the current layout. Sending it saves it to the gallery and refreshes the entire display once.',
  '预览只在本机生成；发送前会检查设备连接、屏型和图片空间。': 'The preview is generated locally. Sending checks the device connection, display model and available gallery space.',
  "设备管理 / 固件": "Device Management / Firmware",
  "网络代理": "Network Proxy",
  "选择网络": "Select Network",
  "正在确认浏览器局域网权限…": "Checking browser permission for local network access…",
  "请先返回首页连接底座蓝牙，再配置 Wi-Fi。": "Return home and connect the dock over Bluetooth before setting up Wi-Fi.",
  "请在浏览器网站设置中允许访问局域网，再点击配置。": "Allow local network access in your browser’s site settings, then try setup again.",
  "浏览器尚未确认局域网权限，请检查网站权限后重试。": "Local network permission has not been confirmed. Check site permissions and try again.",
  "未选择设备或搜索窗口已关闭。点击“搜索新底座”，选择 MSP_ 开头的设备。": "No device selected or the picker was closed. Select Search for a New Dock and choose a device starting with MSP_.",
  "设备已找到，正在绑定到此浏览器…": "Device found. Pairing with this browser…",
  "设备正在完成绑定，请稍后自动重连。": "Pairing is finishing. The device will reconnect automatically.",
  "正在连接已授权底座…": "Connecting to the authorized dock…",
  "已授权 · 正在连接": "Authorized · Connecting",
  "正在搜索底座": "Searching for the dock",
  "墨水屏底座": "E-paper dock",
  "原绑定记录的主人恢复认证": "Recovering authentication for the previously paired owner",
  "正在使用本机主人凭据重新认证": "Reauthenticating with owner credentials from this browser",
  "设备认领（未找到匹配主人记录）": "Claiming device (no matching owner record)",
  "固件协议版本检查": "Checking firmware protocol version",
  "主人凭据未被判定为失效；当前网页无法识别设备固件协议版本。设备绑定记录保留，更新网页后可重新连接。": "This page cannot recognize the firmware protocol version. Your pairing is retained. Update the web interface and reconnect.",
  "正在自动重试": "Retrying automatically",
  "正在验证设备配对材料": "Verifying device pairing credentials",
  "请选择 Wi-Fi，也可手动填写": "Select a Wi-Fi network or enter its name",
  "开放": "Open",
  "需认证": "Secured",
  "未找到可用的 UTF-8 网络名称；可手动填写隐藏网络名称": "No usable UTF-8 network names found. You can enter a hidden network name manually.",
  "Wi-Fi 扫描通信失败。请重新搜索底座并认证。": "The Wi-Fi scan failed. Find the dock and authenticate again.",
  "已主动断开并暂停本页自动重连，底座 Wi-Fi 继续独立运行": "Disconnected. Auto-reconnect is paused and the dock stays on Wi-Fi.",
  "正在连接 Wi-Fi，等待底座获取局域网地址": "Connecting to Wi-Fi and waiting for a local IP address",
  "正在连接 Wi-Fi": "Connecting to Wi-Fi",
  "配网成功": "Network setup complete",
  "Wi-Fi 配网成功": "Wi-Fi setup complete",
  "Wi-Fi 密码或认证错误": "Incorrect Wi-Fi password or authentication failed",
  "未找到 Wi-Fi 热点": "Wi-Fi network not found",
  "Wi-Fi 连接失败": "Wi-Fi connection failed",
  "暂未确认连接结果": "Connection result pending",
  "通信中断，配网结果未确认；正在自动重新连接。": "Connection lost before Wi-Fi setup could be confirmed. Reconnecting…",
  "通信中断，结果未确认": "Connection lost. Result unconfirmed.",
  "蓝牙连接已取消": "Bluetooth connection canceled",
  "无法连接已授权底座": "Could not connect to the authorized dock",
  "请填写设备用户名和配对码": "Enter the device username and pairing code",
  "未绑定 · 点击重新绑定": "Unpaired · Click to rebind",
  "未配网": "Wi-Fi not configured",
  "正在获取…": "Fetching…",
  "当前夜间屏保预览": "Current Night Screensaver Preview",
  "请先添加时间日期组件并保存其设置，再启用夜间屏保。": "Add the Time and Date widget and save its settings before enabling the screensaver.",
  "设备内置夜间屏保资源尚未就绪，请重新读取设置或升级固件。": "Built-in screensaver images are not ready. Reload settings or update firmware.",
  "正在停止自动刷新，保存新时段后发送仪表盘首帧…": "Stopping automatic refresh. The first dashboard frame will be sent after saving the new schedule…",
  "正在保存…": "Saving…",
  "新时段已保存；当前时间不在屏保时段内，已停止自动刷新并发送仪表盘首帧。": "Schedule saved. It is outside screensaver hours, so automatic refresh stopped and the first dashboard frame was sent.",
  "新时段已保存；已触发仪表盘首帧更新，请检查屏幕并重新读取状态。": "Schedule saved and the first dashboard refresh started. Check the display and reload its status.",
  "夜间屏保设置已保存。": "Night screensaver settings saved.",
  "夜间屏保已关闭。": "Night screensaver disabled.",
  "设置读取失败": "Could not read settings",
  "图库读取失败": "Could not read the gallery",
  "设备内置屏保资源未就绪；可重新读取设置。": "Built-in screensaver images are not ready. Reload settings to try again.",
  "网络设置": "Network Settings",
  "SOCKS5 代理": "SOCKS5 Proxy",
  "开启代理": "Enable Proxy",
  "无认证可留空": "Leave blank if authentication is not required",
  "正在读取 ESP 代理设置…": "Reading ESP proxy settings…",
  "请升级固件后配置。": "Update firmware to configure this setting.",
  "探测代理": "Test Proxy",
  "保存到 ESP": "Save to ESP",
  "端口须为 1–65535。": "Enter a port from 1 to 65535.",
  "请输入代理服务器 IPv4 地址。": "Enter the proxy server’s IPv4 address.",
  "设置密码时请同时填写账户。": "Enter a username when setting a password.",
  "首次设置认证时请同时填写账户和密码。": "Enter both username and password when setting up authentication.",
  "配置已变化，请先探测连接。": "Settings changed. Test the connection first.",
  "请先开启代理，再探测连接。": "Enable the proxy before testing.",
  "正在由 ESP 探测代理地址和账户…": "The ESP is testing the proxy address and credentials…",
  "正在通过 BLE 安全会话保存…": "Saving over a secure Bluetooth session…",
  "代理设置已读取。": "Proxy settings loaded.",
  "代理设置已写入 ESP。": "Proxy settings saved to the ESP.",
  "代理设置保存失败，请重试。": "Could not save proxy settings. Try again.",
  "设备故障排查与屏幕输出工具。": "Troubleshooting and display tools.",
  "仪表盘静态预览与发送": "Static Dashboard Preview and Transfer",
  "生成屏幕预览": "Generate Display Preview",
  "发送布局到设备": "Send Layout to Device",
  "下载本次生成的屏幕图片（PNG）": "Download Display Image (PNG)",
  "最终屏幕黑白像素图": "Final Monochrome Display Image",
  "ESP 组件配置": "ESP Widget Configuration",
  "正在读取 ESP 配置": "Reading ESP settings",
  "设备未连接": "Device disconnected",
  "ESP 配置不可用": "ESP settings unavailable",
  "发送布局并开始自动更新": "Send Layout and Start Automatic Updates",
  "连接并认证设备后读取配置。": "Connect and authenticate to read settings.",
  "设备配置未就绪。": "Device settings are not ready.",
  "组件已移除，网格空间已释放。": "Widget removed and grid space freed.",
  "此组件暂不可添加": "This widget cannot be added yet",
  "已到添加上限": "Widget limit reached",
  "设置并添加": "Configure and Add",
  "查看设备图片库": "View Device Gallery",
  "请先选择屏型": "Select a display model first",
  "查看当前天气和未来几小时预报，包括温度、空气质量、湿度和风力。": "See current weather and hourly forecasts, including temperature, air quality, humidity and wind.",
  "查看当前时间、星期和日期，也可以设置时区。": "See the time, day and date in your chosen time zone.",
  "查看农历日期、节气、每日宜忌和时辰信息。": "See the lunar date, solar terms, daily recommendations and traditional hours.",
  "查看今天的待办事项和完成情况。": "See today’s tasks and what’s done.",
  "记录重要日期，查看还剩多少天或已经过去多久。": "Track important dates and see how much time is left or has passed.",
  "查看整月日历和当天日期。": "See the full month with today highlighted.",
  "查看 Bambu 打印机的运行状态、打印进度和剩余时间。": "See your Bambu printer’s status, progress and time remaining.",
  "查看 Claude 或 ChatGPT Codex 的用量和剩余额度。": "See Claude or ChatGPT Codex usage and remaining quotas.",
  "查看 Gmail 收件箱的未读邮件数。每台设备只能配置一个 Gmail 账户。": "See the unread count for one Gmail account per device.",
  "每天显示一句语录，也可以填写自己的句子。": "Show a daily quote or write your own.",
  "暂无组件简介。": "No widget description yet.",
  '墨水屏 · 我的设备': 'E-paper · My Device',
  '墨水屏 · 底座配网': 'E-paper · Dock Setup',
  '连接设备蓝牙需要 HTTPS；开发环境可使用 localhost。': 'Bluetooth connection requires HTTPS; localhost is supported for development.',
  '墨水屏设备管理': 'E-paper Device Manager',
  'MOSHUIPING / 开发验证': 'MOSHUIPING / Preview',
  '连接你的底座': 'Connect Your Dock',
  '连接底座，传输图片并管理 2.4 GHz Wi-Fi。': 'Connect your dock to transfer images and manage 2.4 GHz Wi-Fi.',
  '返回': 'Back', '我的设备': 'My Device', '更多': 'More',
  '确认切换工作模式': 'Confirm Work Mode Change', '取消': 'Cancel', '确认切换': 'Confirm Change',
  'Windows 设备连接测试': 'Windows Device Connection Test',
  '首次搜索并绑定设备后，进入页面自动连接，断线持续重试。换主人时点“重新绑定”，按提示长按 BOOT 2 秒。': 'After the first search and pairing, this page connects automatically and retries after disconnection. To change the owner, select “Rebind” and hold BOOT for 2 seconds as prompted.',
  '当前网络': 'Current Network', '检测网络连接': 'Check Network Connection', '尚未执行连通性检测': 'Connectivity has not been checked',
  '网页不能读取手机 Wi-Fi 名称或密码。当前连接的 Wi-Fi 名称请在手机“设置 → Wi-Fi”中查看。': 'Web pages cannot read your phone’s Wi-Fi name or password. Find the connected network in your phone’s Settings → Wi-Fi.',
  '蓝牙设备': 'Bluetooth Device', '正在检查设备状态…': 'Checking device status…', '搜索设备': 'Search for Device', '重新绑定': 'Rebind',
  '已按住 2 秒，继续': 'Held for 2 seconds, Continue', '绑定为当前主人': 'Set as Current Owner', '验证配对码': 'Verify Pairing Code',
  '断开并暂停重连': 'Disconnect and Pause Reconnect', '忘记本机设备': 'Forget This Device', '连接已授权底座': 'Connect to Authorized Dock',
  '尚未连接': 'Not Connected', '导入本机配对材料': 'Import Pairing File', '设备用户名': 'Device Username', '设备配对码': 'Device Pairing Code',
  '02 / 上传图片': '02 / Upload Image', '选择一张图片': 'Choose an Image', '点击浏览，或把图片拖到这里': 'Browse or drag an image here',
  '选择图片': 'Choose Image', '更换图片': 'Change Image', '使用误差扩散保留照片层次': 'Use dithering to preserve photo detail',
  '7.5 寸照片灰阶增强': '7.5-inch Photo Grayscale Enhancement', '对比度增强': 'Contrast Enhancement', '原图': 'Original',
  '根据当前裁剪区域自动拉伸灰阶。0 为原图；调高后黑白层次更明显。': 'Automatically stretch grayscale in the crop area. 0 keeps the original; higher values increase contrast.',
  '屏幕转换预览': 'Screen Conversion Preview', '上传到设备图片库': 'Upload to Device Gallery',
  '图片保存在底座内，最多20张。上传不自动刷屏；在下方选择“刷新到屏幕”后才执行全刷，旧3.7寸六色屏通常约30秒。': 'Images are stored on the dock, up to 20. Uploading does not refresh the screen. Select “Show on Screen” below to refresh it. The older 3.7-inch six-color screen usually takes about 30 seconds.',
  '设备图片': 'Device Images', '连接设备后读取图片库': 'Connect to read the image gallery', '更新图片列表': 'Refresh Image List',
  '03 / 配置 Wi-Fi': '03 / Set Up Wi-Fi', '蓝牙连接并认证后，将读取底座当前 Wi-Fi 名称、IP 和信号。': 'The dock’s Wi-Fi name, IP address, and signal will be read after Bluetooth connection and authentication.',
  '刷新底座网络状态': 'Refresh Dock Network Status', '扫描底座附近 Wi-Fi': 'Scan Nearby Wi-Fi', '附近 2.4 GHz 网络': 'Nearby 2.4 GHz Networks',
  '热点由 ESP32 扫描，不是读取手机当前连接的 Wi-Fi。': 'The ESP32 scans for networks; this does not read your phone’s current Wi-Fi.',
  '认证后可扫描，也可手动填写名称': 'Scan after authentication or enter a network name',
  'Wi-Fi 名称': 'Wi-Fi Name', 'Wi-Fi 密码': 'Wi-Fi Password', '仅支持 2.4 GHz。开放网络留空密码；暂不支持企业认证或网页认证网络。': '2.4 GHz only. Leave the password blank for open networks. Enterprise and captive-portal networks are not supported.',
  '安全发送并连接': 'Send Securely and Connect', '修改网络配置': 'Edit Network Settings', '返回首页': 'Return Home',
  '连接状态': 'Connection Status', '等待连接底座': 'Waiting for dock connection',
  'Wi-Fi密码不在浏览器持久保存。主人凭据仅保存在当前浏览器，用于自动连接，不上传业务服务器。': 'The Wi-Fi password is not stored persistently in the browser. Owner credentials stay in this browser for automatic connection and are not uploaded to a service.',
  '蓝牙连接': 'Bluetooth', '设备配网': 'Device Wi-Fi', '连接后确认': 'Check after connecting', '等待读取 IP': 'Waiting for IP address', '已连接': 'Connected', 'IP 暂不可用': 'IP unavailable',
  '连接': 'Connection', '图片': 'Images', '显示': 'Display', '已连接设备': 'Connected Device', '显示策略': 'Display Strategy',
  '屏幕连接': 'Screen Connection', '屏幕型号': 'Screen Model', '手动选择屏幕型号': 'Select Screen Model', '请选择屏幕型号': 'Select a screen model',
  '请选择事项来源': 'Select a task source', '请选择 Todoist 或滴答清单。': 'Select Todoist or Dida365.',
  '蓝牙 / 固件': 'Bluetooth / Firmware', 'Wi-Fi 配网': 'Wi-Fi Setup',
  '连接中…': 'Connecting…', '未连接 · 点击连接': 'Disconnected · Connect',
  '未连接 · 连接底座': 'Disconnected · Connect a dock', '已配置 · 未联网': 'Configured · Offline',
  '连接底座后确认': 'Connect dock to check', '暂按在线 · 未检测插拔': 'Assumed online · No plug detection',
  '在线（固件暂按在线处理；未检测物理插拔）': 'Online (firmware assumes the screen is connected; physical insertion and removal are not detected)',
  '工作模式': 'Work Mode', '仪表盘': 'Dashboard', '静态图片': 'Static Images', '电子书': 'E-book', '未来规划': 'Planned', '网络连接': 'Network Connection',
  '7.5 英寸黑白屏': '7.5-inch monochrome screen', '选定屏型后自动适配': 'Adapts to the selected screen',
  '3.7 英寸 E6 六色屏': '3.7-inch E6 six-color screen', '7.5 英寸 GDEY075T7 黑白屏': '7.5-inch GDEY075T7 monochrome screen',
  '仪表盘预览': 'Dashboard Preview', '静态图片设置': 'Static Image Settings', '当前模式': 'Current Mode',
  '读取设备模式后进入设置': 'Read Device Mode to Continue', '仪表盘设置': 'Dashboard Settings',
  '连接并认证底座后读取 ESP 保存的工作模式': 'Connect and authenticate to read the work mode saved on the ESP',
  '请先在上方选择屏幕型号': 'Select a screen model above first', '设备存图预览，不能代表纸面实拍': 'Device image preview; this is not a photograph of the physical screen',
  'AI 使用量': 'AI Usage', '固定占用 1×2 格': 'Fixed size: 1×2 cells', '组件设置': 'Widget Settings',
  'ESP 当前没有可用屏幕型号，图片操作已锁定。请先选择屏幕型号。': 'The ESP reports no usable screen model. Image actions are locked. Select a screen model first.',
  '配置或更换 Wi-Fi': 'Set Up or Change Wi-Fi', '刷新设备网络状态': 'Refresh Device Network Status',
  '底座扫描附近 2.4 GHz 网络。选择网络后，再输入密码。': 'The dock scans for nearby 2.4 GHz networks. Select a network, then enter its password.',
  '裁剪比例和图像算法随 ESP 中保存的屏型选择切换；保存后到图片库手动应用。': 'The crop ratio and image processing follow the screen model saved on the ESP. After saving, apply the image from the gallery.',
  '本页查看屏幕版式；配置账号请从“仪表盘设置”添加 AI 使用量。': 'Preview the screen layout here. Add an AI Usage widget from Dashboard Settings to configure an account.',
  '点击空白处可添加组件；点击组件可进入详细设置，也可拖动更换位置。': 'Click empty space to add; click a widget to edit or drag it to move.',
  '已断开，点击连接设备': 'Disconnected · Click to connect',
  '拖到此处移除组件并释放网格空间': 'Drop here to remove a widget and free its grid space',
  '随机内置屏保图片预览': 'Random Built-in Screensaver Preview', '当前夜间屏保图片预览': 'Current Night Screensaver Preview',
  '放大查看': 'Zoom In', '放大': 'Zoom', '关闭': 'Close', '上传自定义图片': 'Upload Custom Image', '重新读取图库': 'Reload Gallery',
  '目标屏幕': 'Target Screen', '当前屏幕': 'Current Screen',
  '屏幕状态': 'Screen Status', '整体布局': 'Dashboard Layout', '预设组件': 'Widget Presets', '设备管理': 'Device Management',
  '连接网络': 'Connect to Network', '连接底座': 'Connect to Dock',
  '固件信息': 'Firmware Information', '供电与屏幕': 'Power and Screen', '诊断与恢复': 'Diagnostics and Recovery',
  '更换主人需在设备正常启动后长按 BOOT 2 秒。Wi-Fi 和图片保留。': 'To change the owner, hold BOOT for 2 seconds after the device starts. Wi-Fi settings and images are kept.',
  '设置': 'Settings', '保存设置': 'Save Settings', '删除': 'Delete', '查看图片': 'View Image', '刷新到屏幕': 'Show on Screen',
  '连接设备后读取屏幕刷新状态。': 'Connect to read the screen refresh status.',
  '屏幕更新': 'Screen Update', '正在读取…': 'Reading…', '正在更新…': 'Updating…', '重新读取状态': 'Read Status Again',
  '停止自动更新': 'Stop Automatic Updates',
  '连接设备后读取': 'Connect to Read', '正在读取': 'Reading', '正在更新屏幕': 'Updating Screen', '结果待确认': 'Result Unconfirmed',
  '未连接': 'Disconnected', '连接后读取': 'Read after Connecting', '读取失败': 'Read Failed', '自动更新已开启': 'Automatic Updates On',
  '自动更新已开启；屏幕会按计划更新。': 'Automatic updates are on. The screen will update on schedule.',
  '当前屏幕暂不支持仪表盘编辑': 'This screen does not support dashboard editing yet',
  '请先在“屏幕连接”中手动选择屏幕型号。': 'Select a screen model manually under “Screen Connection” first.',
  '当前固件暂不支持': 'Not supported by the current firmware',
  '正在完成更新': 'Finishing Update', '自动更新已停止': 'Automatic Updates Off', '状态未知': 'Status Unknown',
  '本地屏幕预览已生成；此操作没有连接、上传或刷新设备。': 'Local screen preview generated. This did not connect to, upload to, or refresh the device.',
  '屏幕预览生成失败。': 'Failed to generate screen preview.',
  '打开图片': 'Open Image', '图片详情': 'Image Details', '应用到屏幕': 'Show on Screen', '删除图片': 'Delete Image',
  '重新检测网络连接': 'Check Network Again', '正在检测…': 'Checking…', '正在扫描…': 'Scanning…',
  '正在连接…': 'Connecting…', '正在载入图片…': 'Loading image…', '正在载入图片': 'Loading image',
  '蓝牙未连接；重连后读取设备图片库': 'Bluetooth is disconnected. Reconnect to read the device gallery.',
  '连接并认证底座后读取 ESP 屏型': 'Connect and authenticate to read the ESP screen model',
  '待确认': 'Pending Confirmation', '连接并认证设备后读取夜间屏保设置和设备图库。': 'Connect and authenticate to read screensaver settings and the device gallery.',
  '正在读取夜间屏保设置和设备图库…': 'Reading screensaver settings and device gallery…',
  '正在读取设备设置…': 'Reading device settings…', '正在读取设备设置': 'Reading device settings',
  '设备图片库读取中断；正在恢复连接。': 'Gallery read interrupted; reconnecting.',
  '正在读取设备中已保存的原图。这是只读操作，不会刷新屏幕。': 'Reading the original image saved on the device. This is read-only and will not refresh the screen.',
  '正在从设备读取并校验图片…': 'Reading and verifying image from device…', '下载图片': 'Download Image', '重试读取': 'Retry Read',
  '没有安排的一天，也很珍贵': 'A free day is a gift too.', '都搞定啦，辛苦了': 'All done. Great work today.',
  '屏幕型号已保存在 ESP。': 'Screen model saved on the ESP.',
  '当前固件暂按在线处理，尚未检测物理插拔。': 'This firmware currently assumes the screen is online and does not detect physical connection changes.',
  '蓝牙已连接，正在建立本次安全认证': 'Bluetooth connected. Establishing secure authentication.',
  '蓝牙已连接，正在自动验证设备身份': 'Bluetooth connected. Verifying device identity.',
  '正在检查设备状态': 'Checking device status', '配对材料已导入本页内存，请选择底座': 'Pairing file imported into this page. Select a dock.',
  '配对文件无效，请选择该底座的 pairing.json': 'Invalid pairing file. Select the pairing.json for this dock.',
  '请导入配对材料，或填写设备用户名和配对码': 'Import the pairing file or enter the device username and pairing code.',
  '主人认证成功，可以管理 Wi-Fi 或传输图片': 'Owner authentication succeeded. You can manage Wi-Fi or transfer images.',
  '蓝牙断开；图片与预览已保留，重连认证后可重新发送。': 'Bluetooth disconnected. The image and preview are saved; reconnect and authenticate to send again.',
  '请先在首页选择屏幕型号；固件当前暂按屏幕在线处理，即可生成对应图片。': 'Select a screen model on the home page first. This firmware currently assumes the screen is online; you can then prepare an image for it.',
  '图片处理失败，请换一张图片再试': 'Image processing failed. Try another image.', '图片载入失败，请换一张图片再试': 'Image loading failed. Try another image.',
  '图片无法载入裁剪框，请重新选择图片或改用 PNG/JPEG 格式': 'Could not load the image into the crop area. Select it again or use PNG/JPEG.',
  '其他网络 / 手动填写 ›': 'Other Network / Enter Manually ›',
  '仅支持 2.4 GHz。开放网络可留空密码。': '2.4 GHz only. Leave the password blank for open networks.',
  '蓝牙已连接': 'Bluetooth Connected', '蓝牙断开': 'Bluetooth Disconnected', '连接并认证设备后读取': 'Connect and authenticate to read',
  // Image upload and crop editor.
  '添加图片': 'Add Image', '支持 JPG、PNG、WebP，单张不超过 20 MB': 'JPG, PNG, and WebP supported; maximum 20 MB per image.',
  '选区固定为 3:2 比例；拖动选框移动，拖动角点缩放选区。': 'The crop is fixed at 3:2. Drag the frame to move it or drag a corner to resize it.',
  '拖动选框移动，拖动四角缩放；拖动图片或双指／滚轮调整画面。': 'Drag the frame to move it or its corners to resize it. Drag the image or use two fingers/the scroll wheel to adjust it.',
  '选择图片后可预览；通过 BLE 认证后传输。': 'Choose an image to preview it. Transfer starts after BLE authentication.',
  '返回夜间屏保设置': 'Return to Screensaver Settings',
  '设备状态与操作结果': 'Device Status and Operation Results',
  // Screensaver editor.
  '随机内置屏保': 'Random Built-in Screensaver', '夜间屏保图片': 'Screensaver Image', '正在读取设备选项…': 'Loading device options…',
  '设置时段': 'Set Schedule', '按时间日期组件已保存的时区执行，支持跨午夜。': 'Uses the time zone saved by the Time and Date widget. The schedule can cross midnight.',
  '开始时间': 'Start Time', '结束时间': 'End Time', '至': 'to',
  '请先添加时间日期组件并保存其设置，再开启夜间屏保。': 'Add the Time and Date widget and save its settings before enabling the screensaver.',
  '设置保存到 ESP 后生效。': 'Settings take effect after they are saved to the ESP.',
  '有未保存更改；点击“保存设置”后才会应用到设备。': 'You have unsaved changes. Select “Save Settings” to apply them to the device.',
  '设备设置未读取': 'Device settings have not been read',
  '路还很长，休息也是前行': 'There is a long road ahead; rest is part of the journey',
  '敬每一个认真生活的你': 'To everyone who lives with care',
  '山水有归处，疲惫也有': 'There is a place for the weary, as there is for the rivers and hills',
  '万物休歇，愿此间唯余安宁': 'As all things rest, may peace remain here',
  '今日待办：做个好梦': 'Today’s task: have sweet dreams',
  '江南水乡': 'Jiangnan Water Town',
  '放大查看：路还很长，休息也是前行': 'Zoom in: There is a long road ahead; rest is part of the journey',
  '放大查看：敬每一个认真生活的你': 'Zoom in: To everyone who lives with care',
  '放大查看：山水有归处，疲惫也有': 'Zoom in: There is a place for the weary, as there is for the rivers and hills',
  '放大查看：万物休歇，愿此间唯余安宁': 'Zoom in: As all things rest, may peace remain here',
  '放大查看：今日待办：做个好梦': 'Zoom in: Today’s task: have sweet dreams',
  // Shared widget editor labels and countdown settings.
  '倒计时 / 纪念日': 'Countdown / Anniversary', '占用 1×2 格': 'Size: 1×2 cells',
  '组件显示语言': 'Widget Language', '默认语言（当前English）': 'Default (currently English)', '默认语言（当前中文）': 'Default (currently Chinese)',
  '中文（单独指定）': 'Chinese (override)', '语录语言': 'Quote Language', '显示语言': 'Display Language',
  '预设': 'Presets', '预设会填入起始选项，名称和日期仍可修改。': 'Presets fill in initial values. You can still edit the name and date.',
  '倒计时': 'Countdown', '事件名称': 'Event Name', '公历日期': 'Gregorian Date',
  '仅支持公历；生日年龄按输入年份推算，农历节日请填当年的公历日期。': 'Gregorian dates only. Birthday age is based on the entered year. For lunar holidays, enter this year’s Gregorian date.',
  '每年重复': 'Repeat Every Year', '显示方式': 'Display', '距下次': 'Until Next', '已过去': 'Elapsed',
  '图标': 'Icon', '选择预设会自动更换建议图标，也可以在这里自选。': 'A preset suggests an icon. You can also choose one here.',
  '沙漏': 'Hourglass', '毕业': 'Graduation', '蛋糕': 'Cake', '对戒': 'Wedding Rings', '爱心': 'Heart', '星星': 'Star', '日历': 'Calendar',
  '生日': 'Birthday', '结婚纪念日': 'Wedding Anniversary', '在一起': 'Together', '高考': 'College Entrance Exam',
  '开始日期': 'Start Date', '保存并同步到 ESP': 'Save and Sync to ESP', '保存修改': 'Save Changes',
  '屏幕效果预览': 'Screen Preview',
  '按 7.5 英寸屏幕 800×480 的 1×2 格比例显示，手机页面等比缩放。倒数、累计天数、进度和纪念日状态均由日期计算；保存设置会把全部倒计时实例提交到 ESP，由设备按实例计算并回读日期快照；当前仍不触发屏幕刷新。': 'Displayed in a 1×2 cell area on the 800×480 7.5-inch screen and scaled proportionally on phones. Countdown, elapsed days, progress, and anniversary status are date-based. Saving submits all countdown instances to the ESP for calculation and date snapshot readback. This does not refresh the screen.',
  // Common settings and location labels shared by widget editors.
  '数据设置': 'Data Settings', '隐私模式': 'Privacy Mode', '事项来源': 'Task Source',
  '手动事项 + HTTP 推送': 'Manual Tasks + HTTP Push', '滴答清单': 'Dida365', '滴答清单授权': 'Dida365 Authorization',
  '登录 Todoist': 'Sign in to Todoist', '验证并暂存': 'Verify and Stage', 'API 口令': 'API Token',
  '来源互斥，切换不复制事项。Todoist / 滴答清单由 ESP 直接读取原应用并缓存当天快照；手动 + HTTP 来源才可在控制台管理事项。': 'Task sources are mutually exclusive; switching does not copy tasks. The ESP reads Todoist/Dida365 and caches today’s snapshot. Manage tasks here only when using Manual + HTTP.',
  '时间来源': 'Time Source', '自动读取当前时间': 'Read Current Time Automatically', '时区': 'Time Zone',
  '跟随浏览器时区': 'Use Browser Time Zone', '自定义 IANA 时区…': 'Custom IANA Time Zone…',
  '自定义时区标识': 'Custom Time Zone ID', '使用 IANA 时区名称；例如 Asia/Shanghai 或 America/Los_Angeles。': 'Use an IANA time zone, such as Asia/Shanghai or America/Los_Angeles.',
  '华氏温度（°F）': 'Fahrenheit (°F)', '切换为华氏温度': 'Switch to Fahrenheit',
  '温度单位': 'Temperature Unit', '摄氏度 °C': 'Celsius °C', '华氏度 °F': 'Fahrenheit °F',
  '语言也用于城市搜索候选名称。已有城市名称不会自动翻译；切换语言后请重新搜索并选择城市。': 'Language also sets city search results. Saved city names are not translated; search and select the city again after changing language.',
  '当前 ESP 固件未通告华氏温度支持；天气仍按摄氏度显示。': 'The current ESP firmware does not report Fahrenheit support. Weather remains in Celsius.',
  '城市或区县': 'City or District', '重新获取当前位置': 'Get Current Location Again', '使用当前位置': 'Use Current Location',
  '搜索城市': 'Search City', '搜索结果': 'Search Results', '输入完整城市或区县名称，点击“搜索城市”或按回车，再从候选中选择。定位不准或想换城市时也可以在这里搜索。': 'Enter a full city or district name, select Search City or press Enter, then choose a result. Search here if location is inaccurate or you want another city.',
  '例如：渝北区、丰都县': 'For example: Yubei District or Fengdu County',
  '请输入事件名称': 'Enter an event name', '倒计时预设': 'Countdown Presets', '重复事件显示方式': 'Recurring Event Display',
  '倒计时图标': 'Countdown Icon', '倒计时纪念日组件按1×2屏幕区域等比显示': 'Countdown and anniversary widget preview, scaled to a 1×2 screen area',
  '倒数、累计天数、进度和纪念日状态均由日期计算；保存设置会把全部倒计时实例提交到 ESP，由设备按实例计算并回读日期快照；当前仍不触发屏幕刷新。': 'Countdowns, elapsed days, progress, and anniversary status are date-based. Saving submits all countdown instances to the ESP for calculation and date snapshot readback. This does not refresh the screen.',
  'ESP快照日期：': 'ESP snapshot date: ', '；浏览器已保存：': '; saved in browser: ', '；日期一致': '; dates match', '；日期不一致': '; dates differ',
  '；ESP快照标记为旧数据，需等下一次读回确认': '; ESP snapshot is stale and must be confirmed by the next readback',
  '每次进入夜间屏保时随机显示一张，共 5 张。': 'A random image is shown each time the screensaver starts. Five images are available.',
  '图片已按 E6 六色格式在本机转换。连接并认证匹配固件后即可安全传输。': 'Image converted locally to E6 six-color format. Connect and authenticate compatible firmware to transfer it securely.',
  '已生成 800×480、96,000 字节四阶灰度帧；只有当前固件声明匹配屏型能力时才能上传。': 'Generated an 800×480, 96,000-byte four-level grayscale frame. Upload is allowed only when firmware reports support for the selected screen.',
  '正在按裁剪框转换屏幕画面…': 'Converting the image for the screen using the crop frame…',
  '固件未报告当前屏幕型号；已停止生成可上传帧。': 'Firmware did not report the current screen model. Frame generation for upload has stopped.',
  '请拖入 JPG、PNG 或其他常见图片格式': 'Drop a JPG, PNG, or other common image format here.',
  '没有图片': 'No image', '当前固件不支持夜间屏保设置，请升级固件。': 'Night screensaver settings are not supported by the current firmware. Update the firmware.',
  '当前固件未内置夜间屏保图片，请升级固件。': 'The current firmware has no built-in screensaver images. Update the firmware.',
  '固件内置 · 江南水乡': 'Built-in · Jiangnan Water Town', '默认图片 · 江南水乡（固件内置）': 'Default Image · Jiangnan Water Town (built-in)',
  '固件内置江南水乡夜间屏保预览': 'Firmware Built-in Jiangnan Water Town Screensaver Preview',
  '随机内置屏保 · 请升级固件至 0.5.306': 'Random built-in screensaver · Update firmware to 0.5.306',
  '保存夜间屏保设置失败': 'Failed to save screensaver settings', '更新夜间屏保状态失败': 'Failed to update screensaver status',
  '开启夜间屏保': 'Enable Night Screensaver', '关闭夜间屏保': 'Disable Night Screensaver',
  '组件': 'Widget', '添加组件': 'Add Widget', '移除组件': 'Remove Widget', '添加': 'Add', '取消编辑': 'Cancel Editing',
  '天气': 'Weather', '时间日期': 'Time and Date', '农历黄历': 'Lunar Almanac', '今日待办': 'Today’s Tasks',
  'Bambu 打印机': 'Bambu Printer', 'Gmail 未读数': 'Gmail Unread Count', '一言（每日一句）': 'Daily Quote',
  '预览状态（仅示意）': 'Preview State (Illustration Only)',
  '常规列表': 'Normal List', '事项溢出': 'Task Overflow', '全部完成': 'All Complete',
  '英文版': 'English Version', '授权失效': 'Authorization Expired',
  '打印机名称': 'Printer Name', '打印机 IP 地址': 'Printer IP Address', 'LAN 配对码': 'LAN Pairing Code',
  '例如：X2D 书房机': 'For example: X2D Office Printer', '例如：192.168.1.50': 'For example: 192.168.1.50', '打印机显示的 8 位配对码': 'The 8-digit pairing code shown on the printer',
  '名称、IP 和配对码保存在当前浏览器；点击“保存并提交到 ESP”时，已配置的物理打印机列表一次性保存。相同 IP 和配对码的多个组件复用同一 MQTT/TLS 会话与状态；不同打印机需使用不同 IP。名称只用于区分和显示，不尝试从打印机识别型号。': 'Names, IP addresses, and pairing codes are stored in this browser. Select “Save and Sync to ESP” to save the configured printer list. Components with the same IP and pairing code share one MQTT/TLS session and status. Use a different IP for each printer. Names are labels only; printer models are not detected.',
  '今日待办预览可用；手动事项设备存储和当天快照读取尚未接入': 'Today’s Tasks preview is available; manual task storage and daily snapshot readback are not yet supported.',
  '支持手动事项设备存储与当天快照回读；Todoist 授权暂不支持': 'Manual task storage and daily snapshot readback are supported; Todoist authorization is not yet supported.',
  '支持 Todoist OAuth 与当天快照回读；手动事项和供应商来源互斥，动态屏幕运行尚未接入': 'Todoist OAuth and daily snapshot readback are supported. Manual tasks and provider sources are mutually exclusive; dynamic screen rendering is not yet supported.',
  '支持 Todoist OAuth、滴答清单 MCP 与当天快照回读；手动事项和供应商来源互斥，动态屏幕运行尚未接入': 'Todoist OAuth, Dida365 MCP, and daily snapshot readback are supported. Manual tasks and provider sources are mutually exclusive; dynamic screen rendering is not yet supported.',
  '支持一个 Gmail 只读账户；ESP 定时拉取收件箱未读数并回读缓存，不自动刷新屏幕': 'One read-only Gmail account is supported. The ESP periodically reads inbox unread counts and caches them; it does not refresh the screen automatically.',
  '支持最多 18 个倒计时实例的保存与数据回读；动态屏幕运行未接入': 'Saving and readback are supported for up to 18 countdown instances; dynamic screen rendering is not yet supported.',
  '不支持倒计时设置保存和设备端计算': 'Countdown settings and device-side calculation are not supported.',
  '设备端动态绘制已接入：每天按本地日期做黑白初始化，之后每分钟按字段局刷（GDEY075T7）': 'Device-side dynamic rendering is available: initializes in monochrome based on the local date, then refreshes changed fields every minute (GDEY075T7).',
  '最多添加 5 条；自定义内容仅保存在本机浏览器并同步到设备。': 'Add up to five entries. Custom text is stored in this browser and synced to the device.',
  '短句优先放大并居中；长句优先保持单行，必要时按语义断句并将后续行向右下错位。作者署名固定在底部小字区域；自定义语句署名为 Custom。固件屏幕绘制沿用后续统一渲染机制。': 'Short quotes are enlarged and centered. Long quotes stay on one line when possible; otherwise they wrap by meaning with later lines indented. Attribution appears in small text at the bottom. Custom quotes use “Custom” as attribution. Firmware rendering will use the shared renderer.',
  '使用 Google 登录': 'Sign in with Google', 'Gmail 授权': 'Gmail Authorization',
  '本机开发预览使用桌面应用 OAuth 客户端和本机回调。公网服务使用 Web 应用 OAuth 客户端与 HTTPS 回调，请勿将桌面应用客户端用于公网发布。Google Cloud 需启用 Gmail API。应用仅请求 Gmail 只读权限并获取 INBOX 未读数量；面向外部用户正式发布前，需完成 Google 要求的品牌和受限权限验证。': 'The local development preview uses a Desktop OAuth client and a loopback callback. The public service uses a Web application OAuth client and an HTTPS callback; do not use the Desktop client for public release. Enable the Gmail API in Google Cloud. The app requests Gmail read-only access only to retrieve the INBOX unread count. Complete Google branding and restricted-scope verification before releasing to external users.',
  '授权令牌只暂存在本页；点击“保存并同步到 ESP”后 refresh token 才提交设备。ESP 刷新 access token 并每 5 分钟读取 INBOX 未读数。设备 NVS 当前不加密这些组件凭据。': 'The authorization token stays in this page temporarily. The refresh token is sent to the device only after selecting “Save and Sync to ESP”. The ESP refreshes the access token and reads INBOX unread counts every five minutes. These component credentials are not currently encrypted in device NVS.',
  '1×1 黑白卡片：Gmail 图标与“Unread Inbox: 数量”。网页只读 ESP 缓存；当前动态屏幕绘制和自动刷新尚未接入。': 'A 1×1 monochrome card with a Gmail icon and “Unread Inbox: count”. The page reads the ESP cache only; dynamic screen rendering and automatic refresh are not yet supported.',
  // Time-zone choices and remaining widget form copy.
  '中国标准时间 · Asia/Shanghai': 'China Standard Time · Asia/Shanghai', '香港 · Asia/Hong_Kong': 'Hong Kong · Asia/Hong_Kong',
  '台北 · Asia/Taipei': 'Taipei · Asia/Taipei', '日本 · Asia/Tokyo': 'Japan · Asia/Tokyo', '韩国 · Asia/Seoul': 'South Korea · Asia/Seoul',
  '新加坡 · Asia/Singapore': 'Singapore · Asia/Singapore', '曼谷 · Asia/Bangkok': 'Bangkok · Asia/Bangkok', '雅加达 · Asia/Jakarta': 'Jakarta · Asia/Jakarta',
  '印度 · Asia/Kolkata': 'India · Asia/Kolkata', '迪拜 · Asia/Dubai': 'Dubai · Asia/Dubai', '伦敦 · Europe/London': 'London · Europe/London',
  '巴黎 · Europe/Paris': 'Paris · Europe/Paris', '柏林 · Europe/Berlin': 'Berlin · Europe/Berlin', '纽约 · America/New_York': 'New York · America/New_York',
  '芝加哥 · America/Chicago': 'Chicago · America/Chicago', '丹佛 · America/Denver': 'Denver · America/Denver', '洛杉矶 · America/Los_Angeles': 'Los Angeles · America/Los_Angeles',
  '多伦多 · America/Toronto': 'Toronto · America/Toronto', '温哥华 · America/Vancouver': 'Vancouver · America/Vancouver',
  '悉尼 · Australia/Sydney': 'Sydney · Australia/Sydney', '奥克兰 · Pacific/Auckland': 'Auckland · Pacific/Auckland', '协调世界时 · UTC': 'Coordinated Universal Time · UTC',
  '设备最多保存 20 项。已完成事项保留到当天结束；未完成逾期 7 天后于第 8 天清除。设备联网后每天读取当日快照。': 'The device stores up to 20 tasks. Completed tasks remain until the end of the day. Incomplete overdue tasks are removed after seven days. The device reads today’s snapshot daily when online.',
  '事项': 'Task', '例如：提交周报': 'For example: Submit weekly report', '日期': 'Date', '时间（可留空）': 'Time (optional)',
  '最高优先级': 'High Priority', '添加事项': 'Add Task', '重新读取': 'Read Again',
  '连接并认证设备后读取事项。': 'Connect and authenticate to read tasks.', '设备内没有手动事项。': 'No manual tasks on the device.',
  '手动事项': 'Manual Tasks', '编辑': 'Edit', '完成': 'Complete', '撤销完成': 'Undo Complete',
  '隐私模式，仅显示待办数量和逾期数量': 'Privacy mode; show only task and overdue counts',
  'Todoist（固件待升级）': 'Todoist (firmware update required)', '滴答清单（固件待升级）': 'Dida365 (firmware update required)', '粘贴滴答清单 API 口令': 'Paste your Dida365 API token',
  '语句来源': 'Quote Source', '自动': 'Automatic', '自定义语句': 'Custom Quotes', '添加语句': 'Add Quote', '输入一条语句': 'Enter a quote',
  '移除语句': 'Remove Quote', '语句 1': 'Quote 1', '语句 2': 'Quote 2', '语句 3': 'Quote 3', '语句 4': 'Quote 4', '语句 5': 'Quote 5',
  '认证连接后，这里、布局页与首页按实例名称读取 ESP 缓存。网页不直连打印机、不读取 ESP 配对码，也不触发屏幕刷新。': 'After authentication, this page, the layout, and home page read the ESP cache by instance name. The browser does not connect to the printer, read the ESP pairing code, or refresh the screen.',
  '当前温度、空气指数、湿度、风力等级与下方逐时天气合并为同一画面；数值为版式示意': 'Current temperature, air quality, humidity, wind level, and hourly forecast appear in one layout. Values are illustrative.',
  '连接 ESP 读取天气': 'Connect to the ESP to read weather', '等待天气数据': 'Waiting for weather data', '读取 ESP 缓存': 'Read ESP Cache',
  '天气地点已保存在浏览器；下次认证连接 ESP 时同步。': 'Weather location saved in this browser; it will sync the next time you authenticate with the ESP.',
  '设备按地点配置和更新周期获取天气。': 'The device fetches weather based on the configured location and update interval.',
  '坐标已取得，正在通过云端识别城市…': 'Coordinates received. Identifying the city through the cloud…', '正在通过云端搜索城市…': 'Searching for the city through the cloud…',
  '城市文字已修改；搜索并选择候选后才会更新坐标。': 'City text changed. Search and select a result to update coordinates.',
  '使用当前位置，或输入城市后搜索。': 'Use your current location or enter a city and search.', '请允许浏览器定位，然后确认城市名。': 'Allow browser location access, then confirm the city name.',
  '定位失败或超时，请重试或搜索城市。': 'Location failed or timed out. Try again or search for a city.', '未获定位授权。请在浏览器网站权限中允许定位后重试，或搜索城市。': 'Location permission was not granted. Allow location in browser site settings and retry, or search for a city.',
  // Connection, gallery, layout, and asynchronous result messages.
  '安全会话已建立，但网页不支持此固件协议版本；请更新网页后重试。': 'A secure session was established, but this page does not support the firmware protocol. Update the page and try again.',
  '绑定结果未确认，页面会保留本机凭据并自动尝试恢复': 'Binding result is unconfirmed. This page will keep local credentials and try to recover automatically.',
  '绑定未确认 · 正在用本机凭据重试': 'Binding unconfirmed · retrying with local credentials', '绑定已提交 · 正在连接': 'Binding submitted · connecting',
  '已绑定 · 自动重连中': 'Bound · reconnecting automatically', '已绑定 · 正在连接设备…': 'Bound · connecting to device…',
  '已绑定 · 正在恢复连接…': 'Bound · restoring connection…', '已绑定 · 当前浏览器不支持自动恢复连接': 'Bound · this browser cannot restore Bluetooth connections automatically',
  '已绑定 · 缺少此网页的底座蓝牙授权': 'Bound · this page has no Bluetooth permission for the dock',
  '已绑定 · 浏览器拒绝蓝牙服务访问': 'Bound · the browser denied access to the Bluetooth service',
  '已绑定 · 网页与设备固件协议不兼容': 'Bound · this page is incompatible with the device firmware protocol',
  '已绑定 · 设备授权暂未恢复，正在自动重试…': 'Bound · device authorization has not been restored; retrying automatically…',
  '正在连接设备…': 'Connecting to device…', '正在搜索设备…': 'Searching for devices…',
  '未连接 · 搜索设备未成功': 'Disconnected · device search failed',
  '绑定正在提交，请等待底座重启蓝牙服务。': 'Binding is being submitted. Wait for the dock to restart its Bluetooth service.',
  '本机浏览器无法保存组件布局，账号尚未提交到设备。': 'This browser cannot save the widget layout. The account has not been submitted to the device.',
  '本机授权回调端口启动失败；请关闭重复的 Gmail 授权窗口后重试。': 'Could not start the local authorization callback port. Close duplicate Gmail authorization windows and try again.',
  '布局冲突，请先调整位置。': 'Layout conflict. Adjust the positions first.',
  '布局尚未同步；连接并认证设备后可应用到屏幕。': 'Layout has not synced. Connect and authenticate the device before applying it to the screen.',
  '布局尚未应用；请检查连接和设备状态后重试。': 'Layout has not been applied. Check the connection and device status, then try again.',
  '布局图片生成或上传失败；其他图片未主动更改。': 'Could not generate or upload the layout image. Other images were not changed.',
  '布局图片已保存，正在执行全屏刷新…': 'Layout image saved. Refreshing the full screen…',
  '布局校验失败；ESP 保留旧布局，浏览器布局仍已保留。': 'Layout validation failed. The ESP kept the previous layout; the browser layout is unchanged.',
  '布局页没有最终图片预览入口。': 'The layout page does not provide a final image preview.',
  '布局已保存在浏览器；连接设备后同步并应用。': 'Layout saved in this browser. Connect the device to sync and apply it.',
  '布局已变化，当前预设无法应用；请返回列表调整。': 'The layout changed and this preset no longer fits. Return to the list and adjust it.',
  '布局预览已更新，请重新点击发送。': 'Layout preview updated. Select Send again.', '布局预览已更新，请重新点击生成预览。': 'Layout preview updated. Generate the preview again.',
  '布局预览已更新，请重新生成。': 'Layout preview updated. Generate it again.', '测量 PREVGH、PREVGL 对 GND；请记录诊断开始后与结束后的读数。': 'Measure PREVGH and PREVGL against GND. Record readings at the start and end of the diagnostic.',
  '城市查询超时或已取消，请重试。': 'City lookup timed out or was cancelled. Try again.', '城市查询期间蓝牙连接断开；当前坐标已保留，请等待设备自动重连认证后重试。': 'Bluetooth disconnected during city lookup. Coordinates are kept; wait for automatic reconnection and authentication, then try again.',
  '城市查询语言参数无效，请重新连接设备后重试。': 'City lookup language is invalid. Reconnect to the device and try again.', '城市识别失败，请重试或手动搜索城市。': 'Could not identify the city. Try again or search manually.',
  '城市名称最多 80 个字符。': 'City names can contain up to 80 characters.', '传输失败；请重新连接后重试': 'Transfer failed. Reconnect and try again.',
  '此部署尚未配置 Gmail OAuth 客户端；请联系部署者完成服务配置。': 'Gmail OAuth is not configured for this deployment. Contact the deployment owner.',
  '此处无法放置：超出边界或与其他组件冲突。相同尺寸组件可交换。': 'Cannot place it here: it is outside the grid or conflicts with another widget. Widgets of the same size can be swapped.',
  '此固件没有网络状态接口，请升级到 0.3.0': 'This firmware has no network status interface. Update to 0.3.0.',
  '此浏览器已授权底座。页面打开时持续尝试重连，每次重新认证；首次使用其他底座时点“搜索新底座”。': 'This browser is authorized for the dock. This page keeps reconnecting and reauthenticates each time. Select “Search for a New Dock” to use another dock for the first time.',
  '打印机名称不能为空，且最多 32 个 UTF-8 字节。': 'Printer name is required and must be no more than 32 UTF-8 bytes.',
  '当前 ESP 固件不支持英文城市搜索；请更新固件后重试。中文城市搜索仍可使用。': 'The current ESP firmware does not support English city search. Update the firmware and try again; Chinese city search remains available.',
  '当前 ESP 固件未通告华氏温度支持；天气配置未改动。': 'The current ESP firmware did not report Fahrenheit support. Weather settings were not changed.',
  '当前布局已变化，预设占格无法放入；返回列表重新选择。': 'The layout changed and this preset no longer fits. Return to the list and choose another preset.',
  '当前固件不支持 Bambu 配置保存；ESP 未更改，网页草稿仍保存在本地。': 'This firmware does not support saving Bambu settings. The ESP was not changed; the draft remains in this browser.',
  '当前固件不支持 Gmail 配置，请升级固件并重新连接。': 'This firmware does not support Gmail settings. Update the firmware and reconnect.',
  '当前固件不支持 GPT 配置，请更新固件和网页。': 'This firmware does not support GPT settings. Update the firmware and this page.',
  '当前固件不支持保存工作模式到 ESP；请先升级固件。': 'This firmware cannot save the work mode to the ESP. Update the firmware first.',
  '当前固件不支持读取屏幕状态。': 'This firmware does not support reading screen status.',
  '当前固件不支持可靠读取和停止屏幕刷新。': 'This firmware cannot reliably read or stop screen refreshes.',
  '当前固件不支持屏幕连接状态；请更新固件。': 'This firmware does not report screen connection status. Update the firmware.',
  '当前固件不支持屏幕状态，请更新到 0.5.21。': 'This firmware does not support screen status. Update to 0.5.21.',
  '当前固件不支持手动启动仪表盘渲染，请升级固件。': 'This firmware does not support manually starting dashboard rendering. Update the firmware.',
  '当前固件不支持手动事项；请升级固件后重试。': 'This firmware does not support manual tasks. Update the firmware and try again.',
  '当前固件不支持同步此布局。': 'This firmware does not support syncing this layout.',
  '当前固件不支持图片库发送，请先升级固件。': 'This firmware does not support gallery transfers. Update the firmware first.',
  '当前固件不支持仪表盘屏幕刷新。': 'This firmware does not support dashboard screen refresh.',
  '当前固件没有屏型手动选择功能。': 'This firmware does not support manual screen model selection.',
  '当前固件没有仪表盘布局同步接口；浏览器布局仍已保留。': 'This firmware has no dashboard layout sync interface. The browser layout is kept.',
  '当前固件没有仪表盘布局同步接口；ESP 未更改，浏览器布局仍已保留。': 'This firmware has no dashboard layout sync interface. The ESP was not changed; the browser layout is kept.',
  '当前固件尚未开放所选屏型刷新。': 'This firmware does not yet support refreshing the selected screen.',
  '当前固件未报告 GDEY075T7 四阶灰度全刷能力；已阻止操作。': 'This firmware did not report GDEY075T7 four-level grayscale full-refresh support. The operation was blocked.',
  '当前固件未开放此屏幕的图片上传。': 'Image upload is not available for this screen on the current firmware.',
  '当前固件未开放该屏图片上传与刷新。': 'Image upload and refresh are not available for this screen on the current firmware.',
  '当前固件未提供完整网络信息，环境记录未完成。': 'This firmware did not provide complete network information. Environment details were not recorded.',
  '当前固件无法明确停止仪表盘并切换到静态图片模式；图片尚未刷新。': 'This firmware could not confirm that the dashboard stopped and static image mode started. The image was not refreshed.',
  '当前固件暂不支持此屏刷新': 'The current firmware does not support refreshing this screen yet.',
  '当前固件只保存地点，不会自动获取天气；升级支持天气轮询的固件后启用。': 'This firmware saves the location only and does not fetch weather automatically. Update to firmware with weather polling support to enable it.',
  '当前来源由原应用维护事项；请在原应用中添加或修改。': 'Tasks from this source are managed in the original app. Add or edit them there.',
  '当前浏览器不支持网页蓝牙，请使用桌面 Chrome／Edge 或 Android Chrome。': 'This browser does not support Web Bluetooth. Use desktop Chrome/Edge or Android Chrome.',
  '当前浏览器未提供自动恢复蓝牙设备接口。': 'This browser does not provide the Bluetooth device recovery interface.',
  '当前事项来源不允许手动数据操作；请检查来源选择。': 'The current task source does not allow manual task edits. Check the selected source.',
  '当前图片未确认': 'The current image is unconfirmed.',
  '当前网页不是安全连接。网页蓝牙和 USB 串口需要 HTTPS；开发环境可使用 localhost。无需修改浏览器设置。': 'This page is not using a secure connection. Web Bluetooth and USB serial require HTTPS; localhost is supported for development. Do not change browser settings.',
  '当前为普通 HTTP 页面，可预览；蓝牙搜索需要支持的浏览器与可信 HTTPS，或电脑本机 localhost。': 'This is a regular HTTP page and can show previews. Bluetooth search requires a supported browser over trusted HTTPS or localhost on this computer.',
  '当前已连接固件未通告 gmail-v1；Gmail 组件设置未提交。请升级并重连支持 Gmail 的固件。': 'The connected firmware did not report gmail-v1. Gmail settings were not submitted. Update and reconnect to firmware with Gmail support.',
  '倒计时配置已保存在浏览器；请连接并认证 ESP 后再次保存以同步。': 'Countdown settings are saved in this browser. Connect and authenticate with the ESP, then save again to sync.',
  '倒计时配置已保存在浏览器；下次认证连接 ESP 后同步。': 'Countdown settings are saved in this browser and will sync the next time you authenticate with the ESP.',
  '倒计时组件配置超过 18 个；ESP 保留旧配置。': 'More than 18 countdown widgets are configured. The ESP kept the previous settings.',
  '等待当前屏幕事务结束超时': 'Timed out waiting for the current screen operation to finish.',
  '滴答清单 API 口令或网关地址无效；ESP 保留旧设置。': 'Dida365 API token or gateway address is invalid. The ESP kept the previous settings.',
  '滴答清单 API 口令暂存内容无效，请重新验证。': 'The staged Dida365 API token is invalid. Verify it again.',
  '滴答清单 MCP 验证失败': 'Dida365 MCP verification failed.', '滴答清单拒绝了该口令，请检查网页端 API 口令设置。': 'Dida365 rejected this token. Check the API token settings in the Dida365 web app.',
  '滴答清单是唯一事项来源；请在滴答清单中维护事项。ESP 只缓存当天展示快照。': 'Dida365 is the only task source. Manage tasks in Dida365; the ESP only caches today’s display snapshot.',
  '底座报告连接失败，未提供可识别的原因': 'The dock reported a connection failure without a recognized reason.',
  '底座可能已收到配置，但页面没有确认连接结果。页面正在重新连接；恢复后可检查网络状态或重新填写并提交。': 'The dock may have received the settings, but this page did not confirm the result. Reconnecting now; check network status or resubmit after reconnecting.',
  '底座尚未配置 Wi-Fi': 'Wi-Fi is not configured on the dock.', '底座已连接 Wi-Fi 并取得局域网地址。返回首页查看天气和设备数据。': 'The dock connected to Wi-Fi and received a local network address. Return home to view weather and device data.',
  '底座正在保存或删除图片…': 'The dock is saving or deleting an image…', '底座正在扫描附近 2.4 GHz Wi-Fi': 'The dock is scanning nearby 2.4 GHz Wi-Fi networks.',
  '底座正在刷新屏幕，通常约30秒，请等待设备确认完成。': 'The dock is refreshing the screen, usually for about 30 seconds. Wait for device confirmation.',
  '配网超时，结果未确认；正在自动重连以便读取设备状态。': 'Wi-Fi setup timed out and the result is unconfirmed. Reconnecting to read device status.',
  '配网成功，但网络环境记录暂未提交': 'Wi-Fi setup succeeded, but network environment details were not submitted.',
  '配网成功，当前固件无法提供完整网络信息': 'Wi-Fi setup succeeded, but this firmware cannot provide complete network information.',
  '配网成功，网络环境记录已保存': 'Wi-Fi setup succeeded and network environment details were saved.',
  '配置未发送': 'Settings were not sent.', '配置已发送，正在等待底座连接并获取局域网地址；最长等待 45 秒。': 'Settings sent. Waiting for the dock to connect and obtain a local network address; timeout is 45 seconds.',
  '屏幕更新控制失败。': 'Could not control screen updates.', '屏幕更新未成功；可重新开始自动更新。': 'Screen update did not succeed. You can start automatic updates again.',
  '屏幕图片已生成，可下载 PNG 检查；正在准备发送到设备…': 'Screen image generated. Download the PNG to inspect it; preparing to send it to the device…',
  '屏幕未确认': 'Screen update is unconfirmed.', '屏幕已更新，后续内容变化时会自动更新。': 'Screen updated. It will update automatically when content changes.',
  '屏幕已更新；自动更新当前未开启。': 'Screen updated; automatic updates are currently off.', '屏幕已更新；自动更新已开启。': 'Screen updated; automatic updates are on.',
  '屏型保存失败，请重试。': 'Could not save the screen model. Try again.', '屏型不匹配': 'Screen model mismatch',
  '屏型尚未选择。固件当前暂按在线处理，屏型选择会保存在 ESP。': 'No screen model is selected. This firmware currently assumes the screen is online. The selected model is saved on the ESP.',
  '气象数据暂不可用': 'Weather data is temporarily unavailable.', '返回当前工作模式': 'Return to Current Work Mode',
  '读取 ESP 屏幕状态失败；请重连底座。': 'Could not read ESP screen status. Reconnect to the dock.', '读取主人与网络状态': 'Read Owner and Network Status',
  '蓝牙断开，正在尝试恢复连接；每次恢复均重新认证，图片传输需要重新发送。': 'Bluetooth disconnected. Reconnecting and reauthenticating; restart image transfer after reconnecting.',
  '蓝牙连接失败。请重试搜索底座。': 'Bluetooth connection failed. Search for the dock again.', '蓝牙连接与服务发现': 'Bluetooth Connection and Service Discovery',
  '蓝牙未连接，重连后读取底座网络状态；Wi-Fi 独立运行': 'Bluetooth is disconnected. Reconnect to read dock network status; Wi-Fi runs independently.',
  '蓝牙正忙，暂时没读到设备状态。稍后重试。': 'Bluetooth is busy and device status could not be read. Try again later.',
  '蓝牙自动重连中；Wi-Fi 设置不会改变': 'Bluetooth is reconnecting automatically. Wi-Fi settings will not change.',
  '连接底座后读取屏幕状态。': 'Connect to the dock to read screen status.', '连接并认证 ESP 后读取 Gmail 缓存。新授权令牌仅暂存在本页。': 'Connect and authenticate with the ESP to read the Gmail cache. New authorization tokens are stored in this page temporarily.',
  '连接 Claude，查看 5 小时和每周剩余额度。请按下方步骤完成授权。': 'Connect Claude to view remaining five-hour and weekly quotas. Follow the steps below to authorize.',
  '连接 Claude 账号': 'Connect Claude Account', '登录 Claude 并同意授权': 'Sign in to Claude and approve access',
  '点击下方按钮，在新标签页登录 Claude 并同意授权。若只显示“升级到 Max 或 Pro”，请确认当前登录账号有相应订阅。': 'Use the button below to sign in to Claude and approve access in a new tab. If you see only an upgrade prompt, check that the account has an eligible subscription.',
  '复制授权后的完整地址': 'Copy the Full URL After Authorization',
  '回到此页，将完整地址粘贴到下方，点击“验证并获取用量”。成功后，下方预览会显示账号的剩余额度；授权过期时请重新开始。': 'Return here, paste the full URL below, and select “Verify and retrieve usage”. The preview will show the remaining quota when available. Start again if authorization expires.',
  '此实例尚未保存账号。': 'This instance has no saved account.', '此实例已在设备保存；无需重复导入。': 'This instance is already saved on the device; no need to import it again.',
  '登录已失效；请重新 codex login 后导入。': 'Login has expired. Run codex login again, then import.',
  '保存并提交到 ESP': 'Save and Submit to ESP', '固定 1×2；保留安全留白。保存与回读不会刷新实体屏幕。': 'Fixed 1×2 with safe margins. Saving and reading do not refresh the physical screen.',
  '夜间屏保': 'Night Screensaver', 'AI Usage UI 预览': 'AI Usage UI Preview', '电子书 · 未来规划': 'E-book · Planned',
  '按设备屏型支持对应格式与全刷': 'Supports the frame format and full refresh for the selected screen model',
  '磁吸显示板': 'Magnetic Display Panel', '当前固件能力': 'Current Firmware Capabilities',
  '当前固件未提供电量、在座检测和电源控制接口。': 'This firmware does not provide battery, dock-presence, or power-control interfaces.',
  '当前旧屏仅支持六色全刷，通常约 30 秒；新屏参数需实测。': 'The older screen supports six-color full refresh only and usually takes about 30 seconds. New screen timings require measurement.',
  '动态仪表盘计划采用 MONO1；照片及静态图文支持 GRAY2。灰度局刷默认禁用，模式切换重建基线。': 'The dynamic dashboard is planned for MONO1; photos and static graphics use GRAY2. Grayscale partial refresh is disabled by default, and mode changes rebuild the baseline.',
  '共用图库，最多 20 张': 'Shared gallery, up to 20 images', '后续功能': 'Planned Feature', '旧版备忘': 'Legacy Note', '旧版组件': 'Legacy Widget',
  '开始定电平测试': 'Start Static-Level Test', '开始升压测量': 'Start Boost-Voltage Measurement',
  '请替换为预设组件': 'Replace this with a preset widget', '暂未开放': 'Not Available Yet', '正在读取图片记录': 'Reading Image Records',
  '显示板独立电池与离座阅读方案待定；本期保留入口。': 'The display panel battery and off-dock reading plan is undecided; this entry is kept for now.',
  '显示板回座更新，离座断电留图。电池续航针对底座。': 'The display updates when docked and keeps the image without power when removed. Battery life refers to the dock.',
  '选框固定为屏幕 3:2 比例。拖动选框移动，拖动角点缩放选区；拖动图片或双指／滚轮缩放，调整画面位置和大小。': 'The crop frame uses the screen’s 3:2 ratio. Drag the frame to move it, drag a corner to resize, or drag the image/use two fingers or the scroll wheel to position and scale it.',
  '请在设备正常启动后长按 BOOT 2 秒，旧浏览器将失去主人权限。Wi-Fi 和图片保留。': 'After the device starts, hold BOOT for 2 seconds. The previous browser will lose owner access; Wi-Fi and images are kept.',
  'Wi-Fi 连接成功表示底座已获取局域网地址；不代表互联网、天气服务或屏幕已更新。': 'Wi-Fi success means the dock received a local network address. It does not confirm internet access, weather service access, or a screen update.',
  '配网成功后，会记录设备 Wi-Fi 网络名称、接入点标识、局域网地址和访问来源 IP，用于设备管理。': 'After Wi-Fi setup, the device network name, access point ID, local IP address, and source IP are recorded for device management.',
  'BLE 安全认证与 Wi-Fi 配网': 'BLE Secure Authentication and Wi-Fi Setup', 'C02 SPI 线定电平': 'C02 SPI Static-Level Test', 'CS 保持高；选定的信号先保持低电平 20 秒，再保持高电平 20 秒。不会发送面板命令。': 'CS stays high. The selected signal is held low for 20 seconds, then high for 20 seconds. No panel commands are sent.',
  '安全认证': 'Secure Authentication', '版式示意，数据源待接入': 'Layout illustration; data source not connected', '版式示意，预览基础时间/日期': 'Layout illustration with preview time/date',
  '本次生成的屏幕像素预览': 'Screen pixel preview generated for this operation', '城市查询已取消': 'City lookup cancelled',
  '当前固件不支持 Gmail 组件配置。': 'This firmware does not support Gmail widget configuration.', '当前固件不支持打印机组件配置。': 'This firmware does not support printer widget configuration.',
  '当前固件不支持倒计时设备端计算；浏览器配置已保留，设备未更改。': 'This firmware does not support device-side countdown calculations. Browser settings are kept; the device was not changed.',
  '当前固件不支持固件内语录库和离线选句；浏览器配置已保留，设备未更改。': 'This firmware does not support an on-device quote library or offline selection. Browser settings are kept; the device was not changed.',
  '当前固件不支持今日待办配置；浏览器设置已保留。': 'This firmware does not support Today’s Tasks configuration. Browser settings are kept.',
  '当前固件不支持今日待办配置；请更新到支持 agenda-v1 的固件。': 'This firmware does not support Today’s Tasks configuration. Update to firmware that supports agenda-v1.',
  '当前固件不支持时间日期配置同步；浏览器配置已保留，未改设备。': 'This firmware does not support syncing time and date settings. Browser settings are kept; the device was not changed.',
  '当前固件不支持天气地点配置同步；浏览器配置已保留，未改设备。': 'This firmware does not support syncing weather locations. Browser settings are kept; the device was not changed.',
  '当前固件不支持天气地点配置同步；浏览器配置已保留。': 'This firmware does not support syncing weather locations. Browser settings are kept.',
  '当前设备记录的主人认证': 'Owner Authentication Recorded on This Device', '滴答清单 API 口令': 'Dida365 API Token',
  '发现上次使用的已授权底座，正在自动连接…': 'Found the previously authorized dock. Connecting automatically…',
  '该位置已被占用，请选择空格。': 'This position is occupied. Choose an empty cell.', '该位置已经为空。': 'This position is already empty.',
  '格式未知，禁止刷入': 'Unknown format; applying to the screen is blocked', '工作模式保存失败，请重试。': 'Could not save the work mode. Try again.',
  '固件未开放设备图片预览，请从图片库重新读取。': 'This firmware does not support device image previews. Reload the image from the gallery.',
  '固件已开放灰阶图片上传与全刷，实物效果待验收。': 'Grayscale image upload and full refresh are available in firmware; physical results still need verification.',
  '固件已写入并完成回读校验。请连接蓝牙完成绑定。': 'Firmware was written and verified by readback. Connect over Bluetooth to complete pairing.',
  '今日待办保存请求已提交；ESP 将读取 Todoist 当天快照。': 'Today’s Tasks settings were submitted. The ESP will read today’s Todoist snapshot.',
  '今日待办保存请求已提交；ESP 将读取滴答清单当天快照。': 'Today’s Tasks settings were submitted. The ESP will read today’s Dida365 snapshot.',
  '今日待办来源、语言和隐私设置已保存到 ESP；当前不触发屏幕刷新。': 'Today’s Tasks source, language, and privacy settings were saved to the ESP. The screen will not refresh now.',
  '今日待办来源、语言和隐私设置已与 ESP 同步。': 'Today’s Tasks source, language, and privacy settings synced with the ESP.',
  '今日待办配置或授权信息无效；ESP 保留旧设置。': 'Today’s Tasks settings or authorization are invalid. The ESP kept the previous settings.',
  '今日待办配置无效；ESP 未更改。': 'Today’s Tasks settings are invalid. The ESP was not changed.',
  '今日待办设置已保存；手动事项保存在设备。': 'Today’s Tasks settings were saved. Manual tasks are stored on the device.',
  '今日待办设置已与 ESP 同步。': 'Today’s Tasks settings synced with the ESP.', '今日待办组件容量已满；ESP 设置未更改。': 'Today’s Tasks widget capacity is full. ESP settings were not changed.',
  '仅发送 UC8179 上电命令 0x04；不写图、不发刷新命令。保持约 45 秒后自动发送关电与休眠。': 'Sends only UC8179 power-on command 0x04. No image or refresh command is sent. Power-off and sleep commands are sent automatically after about 45 seconds.',
  '旧演示图未能删除，已停止发送；设备上的其他图片未修改。': 'Could not delete the old demo image. Sending stopped; other device images were not changed.',
  '开始和结束时间不能相同。': 'Start and end times must be different.', '开始自动更新': 'Start Automatic Updates', '可放置': 'Can Place', '可刷入当前屏': 'Compatible with Current Screen',
  '固件写入和校验通过，但自动重启信号失败。请短按 RST/EN 后连接蓝牙。': 'Firmware write and verification succeeded, but automatic restart failed. Briefly press RST/EN, then connect over Bluetooth.',
  '蓝牙等待超时：未及时收到已授权底座的广播或 GATT 响应。': 'Bluetooth timed out while waiting for an advertisement or GATT response from the authorized dock.',
  '蓝牙已连接。此设备已获浏览器授权；请导入或填写配对材料并建立本次安全认证。': 'Bluetooth is connected. This device is authorized for this browser. Import or enter pairing credentials to establish this secure session.',
  '浏览器存储不可用，无法将配置持久保存到当前浏览器。': 'Browser storage is unavailable. Settings cannot be saved persistently in this browser.',
  '浏览器读取授权时发生错误，页面将自动重试。': 'An error occurred while reading authorization. This page will retry automatically.',
  '浏览器拦截了授权窗口；请允许此页面打开弹窗后重试。': 'The browser blocked the authorization window. Allow pop-ups for this page and try again.',
  '浏览器未返回已授权设备，主人凭据保留，页面会继续检查授权恢复状态。': 'The browser did not return an authorized device. Owner credentials are kept, and this page will continue checking for authorization recovery.',
  '浏览器无法创建布局文字画布。': 'The browser could not create the layout text canvas.', '浏览器无法创建文字路径诊断图。': 'The browser could not create the text path diagnostic image.',
  '浏览器无法打包屏幕 PNG。': 'The browser could not encode the screen PNG.', '浏览器无法打包文字路径诊断图。': 'The browser could not encode the text path diagnostic image.',
  '浏览器支持 USB 串口与蓝牙。设备访问均由你点击授权。': 'This browser supports USB serial and Bluetooth. You authorize all device access by clicking.',
  '浏览器支持蓝牙搜索，但未提供刷新后自动恢复设备的接口。': 'This browser supports Bluetooth search but cannot automatically restore devices after a refresh.',
  '浏览器支持蓝牙搜索和已授权设备恢复。首次使用请允许蓝牙权限，并打开系统蓝牙。': 'This browser supports Bluetooth search and authorized device recovery. Allow Bluetooth access and turn on system Bluetooth for first use.',
  '每条语句最多 80 个 UTF-8 字节。': 'Each quote can contain up to 80 UTF-8 bytes.', '每条自定义语句最多 80 个 UTF-8 字节。': 'Each custom quote can contain up to 80 UTF-8 bytes.',
  '内置江南水乡图片已就绪。': 'The built-in Jiangnan Water Town image is ready.', '浓雾': 'Dense Fog', '强浓雾': 'Heavy Dense Fog', '强沙尘暴': 'Severe Sandstorm',
  '请求失败': 'Request Failed', '请连接并认证设备后设置夜间屏保。': 'Connect and authenticate the device before configuring the screensaver.',
  '请使用当前位置，或搜索并选择城市，以确认坐标。': 'Use your current location or search for and select a city to confirm its coordinates.',
  '请输入打印机名称，最多 32 个 UTF-8 字节。': 'Enter a printer name, up to 32 UTF-8 bytes.', '请输入打印机显示的 8 位 LAN 配对码。': 'Enter the 8-digit LAN pairing code shown on the printer.',
  '请输入事件名称，显示在组件标题处': 'Enter an event name to show in the widget title', '请输入事件名称。': 'Enter an event name.', '请输入事项名称。': 'Enter a task name.',
  '请输入有效的 API 口令（1–256 个可见 ASCII 字符）。': 'Enter a valid API token (1–256 visible ASCII characters).',
  '请输入有效的 IANA 时区名称，例如 America/Los_Angeles。': 'Enter a valid IANA time zone, such as America/Los_Angeles.',
  '请输入有效的打印机局域网 IPv4 地址。': 'Enter a valid printer LAN IPv4 address.', '请填写或移除空白语句。': 'Fill in or remove the blank quote.',
  '请先连接并认证 ESP，再发送布局。': 'Connect and authenticate with the ESP before sending the layout.', '请先连接并认证 ESP。': 'Connect and authenticate with the ESP first.',
  '请先连接并认证底座，再读取 ESP 屏幕状态。': 'Connect and authenticate with the dock before reading ESP screen status.',
  '请先连接并认证底座，再读取设备图片。': 'Connect and authenticate with the dock before reading device images.',
  '请先连接并认证支持屏型保存的底座。': 'Connect and authenticate with a dock that supports saving screen models.',
  '请先升级到包含 Todoist 授权能力的固件。': 'Update to firmware with Todoist authorization support first.', '请先升级到包含滴答清单支持的固件。': 'Update to firmware with Dida365 support first.',
  '请先完成 Google Gmail 只读授权，再保存组件。': 'Complete Google Gmail read-only authorization before saving the widget.',
  '请先完成 Todoist 授权并暂存，再点击“保存并同步到 ESP”。': 'Complete and stage Todoist authorization, then select “Save and Sync to ESP”.',
  '请先选择夜间屏保图片。': 'Select a screensaver image first.', '请先验证并暂存滴答清单 API 口令，再点击“保存并同步到 ESP”。': 'Verify and stage the Dida365 API token, then select “Save and Sync to ESP”.',
  '请先在首页手动选择屏幕型号': 'Select a screen model manually on the home page first.', '请选择图片文件': 'Select an image file.',
  '请选择有效的公历日期。': 'Select a valid Gregorian date.', '请选择有效的事项来源。': 'Select a valid task source.', '请选择有效时区，或输入有效的 IANA 时区名称。': 'Select a valid time zone or enter a valid IANA time zone.',
  '请在 Google 窗口完成 Gmail 只读授权，本页正在等待回调。': 'Complete Gmail read-only authorization in the Google window. This page is waiting for the callback.',
  '请在 Todoist 窗口完成授权，本页正在等待回调。': 'Complete authorization in the Todoist window. This page is waiting for the callback.',
  '请在浏览器窗口中选择 MSP_ 开头的底座': 'Select a dock whose name starts with MSP_ in the browser dialog.', '请至少添加一条自定义语句。': 'Add at least one custom quote.',
  '确认后保存所选工作模式。': 'Confirm to save the selected work mode.', '认证失败。请检查配对材料，重新搜索底座并认证。': 'Authentication failed. Check the pairing credentials, search for the dock again, and authenticate.',
  '日期不一致': 'Dates do not match', '日期一致': 'Dates match', '尚未绑定 · 搜索设备即可开始': 'Not paired · Search for a device to begin',
  '尚未确认授权状态。完成登录后，本页会自动显示结果。': 'Authorization is unconfirmed. This page will show the result after sign-in.',
  '尚未授权。完成授权后，本页会自动显示结果；凭据只暂存在本页，保存时才提交 ESP。': 'Not authorized yet. This page will show the result after authorization. Credentials stay in this page and are sent to the ESP only when saved.',
  '尚未完成本页授权；已保存账户会在设备连接后显示最近读取状态。': 'Authorization is not complete on this page. Saved accounts show their latest read status after the device connects.',
  '尚未验证 API 口令。口令只暂存在本页，保存时才提交 ESP。': 'The API token has not been verified. It stays in this page and is sent to the ESP only when saved.',
  '尚未验证滴答 API 口令。验证成功后只暂存在本页，保存时才提交 ESP。': 'The Dida365 API token has not been verified. After verification, it stays in this page and is sent to the ESP only when saved.',
  '稍后继续重试': 'Retry Later', '设备持续忙碌，ESP 保留旧布局；浏览器布局已保留，请重新保存以同步。': 'The device remained busy and the ESP kept the previous layout. The browser layout is kept; save again to sync.',
  '设备固件不支持主人绑定，请更新固件。': 'This device firmware does not support owner pairing. Update the firmware.',
  '设备固件尚不支持图片管理，需要升级到0.5.0': 'This firmware does not support image management. Update to 0.5.0.',
  '设备忙碌；布局尚未应用。': 'The device is busy; the layout has not been applied.', '设备图片/屏幕事务仍在运行，请完成后再操作。': 'An image or screen operation is still running. Wait for it to finish before continuing.',
  '设备图片读取失败。': 'Could not read the device image.', '设备图片库仍在处理上一项任务，请稍后重试。': 'The device gallery is still processing the previous task. Try again later.',
  '设备图片库已满；未删除或覆盖其他图片，请先从图片库清理空间。': 'The device gallery is full. No images were deleted or overwritten. Free space in the gallery first.',
  '设备图片预览读取失败，请重新连接后重试。': 'Could not read the device image preview. Reconnect and try again.',
  '设备图库图片': 'Device Gallery Image', '设备图库暂不可读取；连接并认证支持图片库的设备后可选图库图片。': 'The device gallery is unavailable. Connect and authenticate with a device that supports the gallery to choose an image.',
  '设备图库暂无图片；可上传自定义图片。': 'The device gallery has no images. You can upload a custom image.',
  'Google OAuth 客户端无效；请确认使用 Google Cloud 中的 Desktop app 客户端。': 'Invalid Google OAuth client. Confirm that the Google Cloud client type is Desktop app.',
  'Google 拒绝了此 OAuth 客户端类型；请确认私有配置使用 Desktop app 客户端。': 'Google rejected this OAuth client type. Check that the private deployment uses a Desktop app client.',
  'Google 要求换票请求带上 OAuth 客户端生成的 secret。请检查 Node 服务端配置并重启服务后重试。': 'Google requires the OAuth client secret in the token exchange. Check the Node service configuration, restart the service, and try again.',
  'Node 服务缺少 Gmail OAuth 配置；请检查服务端配置并重启 Node。': 'The Node service is missing Gmail OAuth configuration. Check its server settings and restart Node.',
  'Google 回调配置不匹配；请确认使用 Desktop app 客户端并重新发起授权。': 'The Google callback configuration does not match. Use a Desktop app client and authorize again.',
  'Google 未接受本次 PKCE 校验；请重新发起授权。': 'Google rejected the PKCE verification. Authorize again.',
  'Google 未接受授权码交换类型；请重试，若仍失败请报告此错误。': 'Google rejected the authorization code exchange type. Try again; report this error if it continues.',
  'Google 未接受本次授权码；授权码只能使用一次，请重新登录授权。': 'Google rejected this authorization code. Codes can only be used once; sign in and authorize again.',
  'Google 未返回可长期刷新的令牌；请重试授权，并确认授权窗口显示 Gmail 只读权限。': 'Google did not return a refresh token. Authorize again and confirm the consent window shows read-only Gmail access.',
  'Google 返回的令牌数据格式无效；请重新授权。': 'Google returned an invalid token response. Authorize again.',
  'Node 服务未配置 Gmail OAuth 客户端，无法完成授权。': 'The Node service has no Gmail OAuth client configured, so authorization cannot complete.',
  'ESP 尚未确认 Gmail 授权保存结果；请检查设备连接后重试。': 'The ESP has not confirmed that Gmail authorization was saved. Check the device connection and try again.',
  'Gmail 配置无效，ESP 未更改原配置。': 'Invalid Gmail settings. The ESP kept the previous configuration.', 'Gmail 授权信息无效，请重新授权。': 'Gmail authorization is invalid. Authorize again.',
  'ESP 活跃组件数量已达上限，原配置保留。': 'The ESP has reached its active widget limit. The previous configuration was kept.', 'ESP 正在保存其他设置，请稍后重试。': 'The ESP is saving other settings. Try again later.',
  'ESP 保存失败，原配置保留。': 'The ESP could not save the settings. The previous configuration was kept.', 'ESP 暂无足够内存，原配置保留。': 'The ESP does not have enough memory. The previous configuration was kept.',
  'ESP 上没有这条 Gmail 授权记录。': 'This Gmail authorization was not found on the ESP.', 'Gmail 授权已失效，请重新授权；ESP 保留最后一次有效读数。': 'Gmail authorization expired. Authorize again; the ESP kept the last valid reading.',
  'Google 拒绝了 Gmail 查询。请检查 Gmail API、只读授权范围和配额；ESP 保留最后一次有效读数。': 'Google rejected the Gmail request. Check the Gmail API, read-only scope, and quota. The ESP kept the last valid reading.',
  'ESP 无法连接 Google 授权服务；稍后会重试，旧读数仍保留。': 'The ESP could not reach Google authorization services. It will retry later; the previous reading is kept.',
  'ESP 暂时无法连接 Gmail；稍后会重试，旧读数仍保留。': 'The ESP could not reach Gmail. It will retry later; the previous reading is kept.', 'Google 授权服务返回错误；请检查 OAuth 客户端设置。': 'Google authorization returned an error. Check the OAuth client settings.',
  'Gmail API 返回错误；请检查 Gmail API 和 Google Cloud 配额。': 'The Gmail API returned an error. Check the API and Google Cloud quota.', 'Gmail API 返回的数据无法识别；旧读数仍保留。': 'The Gmail API returned an unrecognized response. The previous reading is kept.',
  'Google 授权返回的数据无法识别，请重新授权。': 'Google authorization returned an unrecognized response. Authorize again.', 'Google 返回的数据超出设备限制；旧读数仍保留。': 'Google returned more data than the device can handle. The previous reading is kept.', '未知错误': 'Unknown error',
  '正在准备 Google 授权…': 'Preparing Google authorization…', '正在确认 Google 授权并暂存 refresh token…': 'Verifying Google authorization and staging the refresh token…',
  '授权成功。令牌仅暂存在本页；点击“保存并同步到 ESP”后提交设备。': 'Authorization succeeded. The token stays in this page until you select “Save and Sync to ESP”.', '授权等待超时，请重新登录。': 'Authorization timed out. Sign in again.', '授权会话已过期，请重新登录。': 'The authorization session expired. Sign in again.',
  '正在准备 Todoist 授权…': 'Preparing Todoist authorization…', '正在确认 Todoist 授权，并将凭据暂存到本页…': 'Verifying Todoist authorization and staging credentials in this page…',
  'Todoist 授权成功。凭据仅暂存在本页；点击页面底部“保存并同步到 ESP”后才会提交。': 'Todoist authorization succeeded. Credentials stay in this page until you select “Save and Sync to ESP”.', '正在通过滴答清单 MCP 验证口令…': 'Verifying the token through Dida365 MCP…',
  '授权窗口在完成前已关闭，请重新登录。': 'The authorization window closed before completion. Sign in again.', '无法启动授权': 'Could not start authorization',
  'Gmail 授权已失效。请重新授权并保存组件；设备仍保留最后一次有效未读数。': 'Gmail authorization expired. Authorize again and save the widget. The device kept the last valid unread count.',
  '这块主板的换绑还未完成。请到“固件”页面完成蓝牙验证。': 'Rebinding this board is not complete. Finish Bluetooth verification on the Firmware page.',
  '事项来源凭据暂存内容无效；ESP 未更改。': 'Staged task-source credentials are invalid. The ESP was not changed.',
  '时间日期设置已保存在浏览器；下次认证连接 ESP 时同步。': 'Time and date settings were saved in this browser. They will sync the next time you authenticate with the ESP.',
  '设备正忙，时间日期配置仍保存在浏览器；稍后保存或重新连接再同步。': 'The device is busy. Time and date settings remain in this browser; save again later or reconnect to sync.',
  'ESP 不支持所选 IANA 时区；设备保留旧配置，浏览器配置仍已保存。请选择设备支持的时区后重试。': 'The ESP does not support the selected IANA time zone. The device kept the previous settings, and the browser settings were saved. Choose a supported time zone and try again.',
  'ESP 时间日期组件最多保存 18 个实例；设备保留旧配置。': 'The ESP stores up to 18 Time and Date instances. The previous device settings were kept.',
  '时间日期组件配置无效；ESP 保留旧配置，浏览器配置仍已保存。': 'Time and Date settings are invalid. The ESP kept the previous settings; browser settings were saved.',
  // Remaining component editor copy and live states found in the full route audit.
    '选择要添加的预设组件': 'Choose a Widget Preset to Add',
  '请先确认天气组件画面；地点、天气来源和更新频率等设置项后续设计。': 'Review the weather widget preview first. Location, weather source, and update frequency settings are still being designed.',
  '这是旧版组件，建议从预设目录更换。': 'This is a legacy widget. Replace it from the preset catalog.', '未映射预设': 'Unmapped Preset',
  '未设置': 'Not Set', '选择城市': 'Select City', '夜间晴朗': 'Clear at Night', '显示缓存天气': 'Showing Cached Weather',
  '正在获取天气': 'Fetching Weather', '天气获取失败': 'Could Not Fetch Weather', 'ESP 天气快照格式无效': 'Invalid ESP weather snapshot format',
  'ESP 缓存不可用': 'ESP cache unavailable', '固件不支持读回': 'Firmware does not support readback', 'ESP 未保存此地点': 'This location is not saved on the ESP',
  '雾': 'Fog', '大雾': 'Dense Fog', '特强浓雾': 'Very Dense Fog', '霾': 'Haze', '中度霾': 'Moderate Haze', '重度霾': 'Heavy Haze',
  '严重霾': 'Severe Haze', '扬沙': 'Blowing Sand', '浮尘': 'Dust', '沙尘暴': 'Sandstorm', '空气指数': 'Air Quality Index', '湿度': 'Humidity',
  '风力等级': 'Wind Level', '逐时天气': 'Hourly Forecast', '添加一条自定义语句': 'Add a Custom Quote', '设备每日 00:00 从内置语录中选句': 'The device selects a built-in quote daily at 00:00',
  '尽信书': 'Believe Every Word',  '中文': 'Chinese', '作者': 'Author', '来源': 'Source',
  '默认语言（当前英文）': 'Default (currently English)',
  '查找当前位置': 'Find Current Location',   '请输入城市名称': 'Enter a city name',



  '最大长度为 80 个 UTF-8 字节。': 'Maximum length is 80 UTF-8 bytes.', '事项最多 48 个 UTF-8 字节。': 'Tasks can contain up to 48 UTF-8 bytes.',
      '移除': 'Remove',
  '移除语句 1': 'Remove Quote 1', '移除语句 2': 'Remove Quote 2', '移除语句 3': 'Remove Quote 3', '移除语句 4': 'Remove Quote 4', '移除语句 5': 'Remove Quote 5',







  '先保存组件，再进入设置管理设备内事项。手动事项保存在 ESP，不写入浏览器。云端 HTTP 推送接口尚未开放。': 'Save the widget first, then open settings to manage device tasks. Manual tasks are stored on the ESP, not in the browser. The cloud HTTP push endpoint is not available yet.',
  '先保存“手动事项 + HTTP 推送”来源，再管理设备内事项。': 'Save “Manual Tasks + HTTP Push” as the source before managing device tasks.',


  '手动事项是当前可用来源，保存在设备；HTTP 推送服务端接口后续接入。': 'Manual Tasks is the available source and is stored on the device. The HTTP push service endpoint will be added later.',
  'Todoist 是唯一事项来源；请在 Todoist 中维护事项。ESP 只缓存当天展示快照。': 'Todoist is the only task source. Manage tasks in Todoist; the ESP only caches today’s display snapshot.',



     ' · 全天': ' · All day', ' · 高优先级': ' · High priority', ' · 已完成': ' · Completed',


  '完成 Google 只读授权后，保存时才会把令牌提交到 ESP。': 'The token is sent to the ESP only when saving, after Google read-only authorization is complete.',

  '你可以在列表中拖动组件调整位置；选择空格添加组件。': 'Drag widgets in the layout to move them. Select an empty cell to add a widget.',
  '布局适配 7.5 英寸黑白屏；当前所选屏型使用静态图片模式。': 'The layout is designed for a 7.5-inch monochrome screen. The selected screen model is currently in static image mode.',
  '点击“登录 Todoist”，在新窗口登录并授权读取。授权回调完成后，本页会自动确认并显示成功或失败。refresh token 只暂存在本页；点击页面底部“保存并同步到 ESP”后才提交设备。ESP 自动刷新 token，并直接连接 Todoist 拉取当天事项；设备仅缓存当天快照。': 'Select “Sign in to Todoist” and grant read access in the new window. This page detects the callback and reports success or failure automatically. The refresh token stays temporarily in this page and is sent to the ESP only when you select “Save and Sync to ESP”. The ESP refreshes it automatically and connects directly to Todoist for daily updates. Only today’s snapshot is cached on the ESP.',
  '在滴答清单网页版打开「头像 → 设置 → 账户与安全 → API 口令」，创建并复制口令。本接入只通过滴答官方 MCP 调用只读任务和清单查询。\n点击“验证并暂存”检查访问权限。口令只暂存在本页，点击“保存并同步到 ESP”后才写入组件现有设置；ESP 直接连接滴答清单获取当天事项，设备仅缓存当天快照。': 'In Dida365 Web, open Avatar → Settings → Account & Security → API Token, then create and copy a token. This integration only calls read-only task and project tools through Dida365 MCP.\nSelect “Verify & stage” to check access. The token stays in this page until you select “Save and Sync to ESP”; the ESP stores it in this component’s existing settings and connects directly to Dida365 for daily updates. Only today’s snapshot is cached on the ESP.',
  '已取消 Google 授权。': 'Google authorization cancelled.', 'Google 授权已失效，请重新授权。': 'Google authorization expired. Authorize again.',
  'ESP 正在读取 Gmail 未读数。': 'The ESP is reading Gmail unread counts.', '事项已保存到 ESP。': 'Task saved to the ESP.', '事项已从 ESP 删除。': 'Task deleted from the ESP.',
  '已在 ESP 标记完成。': 'Marked complete on the ESP.', '已在 ESP 撤销完成。': 'Marked incomplete on the ESP.', '正在保存到 ESP…': 'Saving to the ESP…', '正在从 ESP 删除事项…': 'Deleting task from the ESP…',
  '正在更新完成状态…': 'Updating completion status…', '正在读取 ESP 中的手动事项…': 'Reading manual tasks from the ESP…', 'BLE 通信中断': 'BLE connection interrupted',
  'BLE通信中断': 'BLE connection interrupted', '蓝牙通信中断': 'Bluetooth connection interrupted', '（固件待升级）': '(firmware update required)',

     '选择图片文件': 'Choose Image File',
  '计时组件': 'Timer Widget', '时区不受支持': 'Time zone not supported', '保存组件设置': 'Save Widget Settings',
  '倒计时组件预览': 'Countdown Widget Preview', '倒计时实例': 'Countdown Instance',



  '未设置图片': 'No image selected', '已开启': 'Enabled', '已关闭': 'Disabled',



   '连接并认证设备后读取 ESP 屏幕型号': 'Connect and authenticate to read the ESP screen model', 'ESP 状态待确认': 'ESP status pending confirmation',
  '保存时同步到 ESP': 'Sync to ESP when saving',
  'Todoist 来源生效后，请在原应用中维护事项；本页不会创建另一份清单。': 'After the Todoist source takes effect, manage tasks in Todoist. This page will not create a separate task list.',
  '滴答清单 来源生效后，请在原应用中维护事项；本页不会创建另一份清单。': 'After the Dida365 source takes effect, manage tasks in Dida365. This page will not create a separate task list.',
  '已载入此浏览器保存的城市设置。': 'Loaded the city settings saved in this browser.',
  '自动更新已停止。': 'Automatic updates have stopped.',
  '中国黄历结合农历、节气和传统择日习俗，提供每日宜忌与时辰参考。': 'A Chinese almanac combines the lunar calendar, solar terms, and traditional date-selection customs, with daily guidance on suitable activities and times.',
};

const ENGLISH_ATTRIBUTES: Record<string, string> = {
  '固定 3:2 图片裁剪区域': 'Fixed 3:2 image crop area',
  '要显示的图片区域': 'Image area to display',
  '屏幕灰阶或色彩量化预览': 'Screen grayscale or color quantization preview',
  '已绑定 · 当前浏览器不支持自动恢复连接。点击连接设备后，浏览器会打开蓝牙设备选择窗口。': 'Bound · This browser cannot restore the connection automatically. Click to connect and choose the device in the Bluetooth picker.',
};

const COMPATIBILITY_PHRASES: Record<string, string> = {
  '支持最多 18 个倒计时实例的保存与数据回读': 'Saving and readback are supported for up to 18 countdown instances',
  '动态屏幕运行未接入': 'dynamic screen rendering is not yet supported',
  '不支持倒计时设置保存和设备端计算': 'countdown settings and device-side calculation are not supported',
  '支持时间日期配置保存和四灰静态快照': 'saving time and date settings and four-level grayscale snapshots is supported',
  '支持四灰静态快照上传': 'four-level grayscale snapshot upload is supported',
  '不支持底座动态组件运行': 'dock-side dynamic widgets are not supported',
  '设备端动态绘制已接入：每天按本地日期做黑白初始化，之后每分钟按字段局刷（GDEY075T7）': 'Device-side dynamic rendering is available: it initializes in monochrome using the local date, then refreshes changed fields every minute (GDEY075T7)',
  '支持 Todoist OAuth、滴答清单 MCP 与当天快照回读；手动事项和供应商来源互斥，动态屏幕运行尚未接入': 'Todoist OAuth, Dida365 MCP, and daily snapshot readback are supported. Manual tasks and provider sources are mutually exclusive; dynamic screen rendering is not yet supported',
  '支持 Todoist OAuth 与当天快照回读；手动事项和供应商来源互斥，动态屏幕运行尚未接入': 'Todoist OAuth and daily snapshot readback are supported. Manual tasks and provider sources are mutually exclusive; dynamic screen rendering is not yet supported',
  '支持手动事项设备存储与当天快照回读；Todoist 授权暂不支持': 'Manual task storage and daily snapshot readback are supported; Todoist authorization is not yet supported',
  '今日待办预览可用；手动事项设备存储和当天快照读取尚未接入': 'Today’s Tasks preview is available; manual task storage and daily snapshot readback are not yet supported',
  '支持一个 Gmail 只读账户；ESP 定时拉取收件箱未读数并回读缓存，不自动刷新屏幕': 'One read-only Gmail account is supported. The ESP periodically reads inbox unread counts and caches them; it does not refresh the screen automatically',
  '不支持 Gmail 授权和未读数读取': 'Gmail authorization and unread count reading are not supported',
  '支持最多 18 个倒计时实例的保存与数据回读；动态屏幕运行未接入': 'Saving and readback are supported for up to 18 countdown instances; dynamic screen rendering is not yet supported',
  '不支持打印机 LAN 配置保存；动态屏幕组件仍未接入': 'printer LAN configuration saving is not supported; dynamic screen widgets are not yet supported',
  '不支持 GDEY075T7 四灰静态快照上传；不支持底座动态组件运行': 'GDEY075T7 four-level grayscale snapshot upload and dock-side dynamic widgets are not supported',
  '支持 GPT 与 Claude 授权、保存和设备用量回读': 'GPT and Claude support authorization, saving, and reading usage from the device',
  '支持 GPT 与 Claude 临时授权预览；Claude 暂不保存，动态屏幕运行未接入': 'GPT and temporary Claude authorization previews are supported. Claude account saving and dynamic screen rendering are not yet supported',
  '支持 GPT 账号预览、保存和用量回读；动态屏幕运行未接入': 'GPT account preview, saving, and usage readback are supported; dynamic screen rendering is not yet supported',
  '尚不支持 GPT 账号配置': 'GPT account configuration is not yet supported',
  '固件内置只读黄历表，但尚未开放当天数据读回；动态屏幕运行未接入': 'Firmware includes a read-only almanac table, but daily data readback and dynamic screen rendering are not yet supported',
  'H5 从设备内置表读取当天黄历，时辰按设备北京时间更新；动态屏幕运行未接入': 'H5 reads today’s almanac from the device table and updates the Chinese hour using device time; dynamic screen rendering is not yet supported',
  'H5 从设备内置黄历表读取当天黄历，时辰按设备北京时间更新；': 'H5 reads today’s lunar almanac from the firmware’s built-in table; the Chinese double-hour follows Beijing time reported by the device. ',
  '黄历卡片仅为 H5 示例；固件内静态黄历数据尚未提供': 'The almanac card is an H5 preview only; firmware does not provide static almanac data',
  '语录库存于 Flash，ESP 离线选句并回读快照；动态屏幕运行未接入，可从布局页发送当前静态预览': 'The quote library is stored in Flash. The ESP selects quotes offline and returns snapshots; dynamic rendering is not supported. You can send the current static preview from the layout page',
  '不支持固件内语录存储和离线选句；屏幕显示未实现': 'Firmware quote storage, offline selection, and screen display are not supported',
};

function translateCompatibility(value: string) {
  let result = value.replace(/^固件\s+([^：]+)：/, 'Firmware $1: ');
  const printerLimit = result.match(/支持最多\s+(\d+) 台打印机 LAN 配置/);
  if (printerLimit) result = result.replace(printerLimit[0], `LAN configuration for up to ${printerLimit[1]} printers is supported`);
  for (const [chinese, english] of Object.entries(COMPATIBILITY_PHRASES)) result = result.replaceAll(chinese, english);
  return result;
}

const hashValue = location.hash.slice(1);
const hashQueryIndex = hashValue.indexOf('?');
const hashRoute = hashQueryIndex < 0 ? hashValue : hashValue.slice(0, hashQueryIndex);
const hashParameters = hashQueryIndex < 0 ? null : new URLSearchParams(hashValue.slice(hashQueryIndex + 1));
const searchParameters = new URLSearchParams(location.search);
const hashLanguage = hashParameters?.get('lang')?.trim().toLowerCase();
const queryLanguage = (searchParameters.get('lang') ?? hashLanguage)?.trim().toLowerCase();
const override: UiLanguage | null = queryLanguage === 'en' ? 'en' : queryLanguage === 'zh' ? 'zh' : null;
// Move a hash-suffix language parameter to the normal query string. This keeps
// it intact when the app changes hash routes through links.
if ((hashLanguage === 'en' || hashLanguage === 'zh') && !searchParameters.has('lang')) {
  const url = new URL(location.href);
  url.hash = hashRoute;
  url.searchParams.set('lang', hashLanguage);
  history.replaceState(history.state, '', url);
}
const browserLanguages = navigator.languages?.length ? navigator.languages : [navigator.language];
const preferredBrowserLanguage = browserLanguages.map(value => value.toLowerCase()).find(value => value.startsWith('en') || value.startsWith('zh'));
export const uiLanguage: UiLanguage = override ?? (preferredBrowserLanguage?.startsWith('en') ? 'en' : 'zh');
export const isEnglish = uiLanguage === 'en';

document.documentElement.lang = isEnglish ? 'en' : 'zh-CN';

function translateNode(node: Node) {
  if (node.nodeType === Node.TEXT_NODE) {
    if (node.parentElement?.closest('svg')) return;
    const value = node.nodeValue;
    if (value !== null) {
      const normalized = value.trim();
      if (node.parentElement?.id === 'network-summary' || node.parentElement?.id === 'network-result') {
        const connectedNetwork = normalized.match(/^已连接 Wi-Fi：(.+?) · IP：(.+?) · 信号：(.+) dBm$/);
        if (connectedNetwork) {
          const signal = connectedNetwork[3] === '未知' ? 'unknown' : connectedNetwork[3];
          node.nodeValue = value.replace(normalized, `Connected to Wi-Fi: ${connectedNetwork[1]} · IP: ${connectedNetwork[2]} · Signal: ${signal} dBm`);
          return;
        }
        const configuredNetwork = normalized.match(/^已配置 Wi-Fi：(.+)，当前未联网，设备会自动重连$/);
        if (configuredNetwork) {
          node.nodeValue = value.replace(normalized, `Wi-Fi configured: ${configuredNetwork[1]}; currently offline, the device will reconnect automatically`);
          return;
        }
      }
      if (node.parentElement?.id === 'home-ble') {
        const connectedFirmware = normalized.match(/^已连接（固件版本：([^）]+)）$/);
        if (connectedFirmware) {
          node.nodeValue = value.replace(normalized, `Connected (firmware version: ${connectedFirmware[1]})`);
          return;
        }
      }
      if (node.parentElement?.id === 'screensaver-summary-text') {
        const phrases: Record<string, string> = {
          '已开启': 'Enabled', '已关闭': 'Disabled', '随机内置屏保': 'Random built-in screensaver',
          '固件内置 · 江南水乡': 'Built-in: Jiangnan Water Town', '默认图片 · 江南水乡（固件内置）': 'Default image · Jiangnan Water Town (built-in)',
          '未设置图片': 'No image selected', '有未保存更改，设备仍使用已保存设置': 'Unsaved changes; the device still uses saved settings',
        };
        let translatedSummary = normalized;
        for (const [chinese, english] of Object.entries(phrases).sort(([a], [b]) => b.length - a.length)) translatedSummary = translatedSummary.replaceAll(chinese, english);
        translatedSummary = translatedSummary.replace(/ · ([^·]+)$/, (match, detail: string) => ENGLISH[detail] ? ` · ${ENGLISH[detail]}` : match);
        if (translatedSummary !== normalized) node.nodeValue = value.replace(normalized, translatedSummary);
        return;
      }
      if (node.parentElement?.id === 'countdown-device-readback') {
        const phrases: Record<string, string> = {
          'ESP倒计时快照读取失败': 'Failed to read the ESP countdown snapshot',
          '正在读取ESP倒计时快照': 'Reading the ESP countdown snapshot',
          'ESP快照未包含此实例': 'The ESP snapshot does not include this instance',
          '等待ESP倒计时快照': 'Waiting for the ESP countdown snapshot',
          'ESP快照日期：': 'ESP snapshot date: ', '；浏览器已保存：': '; saved in browser: ',
          '日期一致': 'dates match', '日期不一致': 'dates differ',
          'ESP快照标记为旧数据，需等下一次读回确认': 'ESP snapshot is stale; confirm it on the next readback',
          '当前未保存编辑：': 'unsaved page edit: ', '页面日期：': 'Page date: ',
          '（无法判断ESP保存值）': ' (ESP saved value unknown)',
        };
        let translatedReadback = normalized;
        for (const [chinese, english] of Object.entries(phrases)) translatedReadback = translatedReadback.replaceAll(chinese, english);
        if (translatedReadback !== normalized) node.nodeValue = value.replace(normalized, translatedReadback);
        return;
      }
      if (node.parentElement?.id === 'image-info') {
        let translatedInfo = normalized;
        translatedInfo = translatedInfo.replaceAll('黑白四阶灰度', 'four-level grayscale');
        translatedInfo = translatedInfo.replaceAll('六色', 'six-color');
        translatedInfo = translatedInfo.replaceAll('增强 ', 'enhancement ');
        translatedInfo = translatedInfo.replaceAll('拖动选框移动，拖动四角缩放；拖动图片或双指／滚轮调整画面。', ENGLISH['拖动选框移动，拖动图片或双指／滚轮调整画面。'] ?? '');
        if (translatedInfo !== normalized) node.nodeValue = value.replace(normalized, translatedInfo);
        return;
      }
      if (node.parentElement?.tagName === 'SMALL' && node.parentElement.parentElement?.closest('.component-preset-summary') && /^固件\s+[^：]+：/.test(normalized)) {
        const translatedCompatibility = translateCompatibility(normalized);
        if (translatedCompatibility !== normalized) node.nodeValue = value.replace(normalized, translatedCompatibility);
        return;
      }
      const translated = ENGLISH[normalized];
      if (translated) {
        const parent = node.parentElement;
        if (parent?.childNodes.length === 1) parent.dataset.uiOriginalText = normalized;
        node.nodeValue = value.replace(normalized, translated);
        return;
      }
      if (node.parentElement?.id === 'screensaver-status') {
        const translatedStatus = normalized
          .replace(/^设置读取失败：(.+?)(；设备图库已读取。)?$/, (_, detail, gallery) =>
            `Could not read settings: ${ENGLISH[detail] ?? detail}${gallery ? ' · Device gallery loaded.' : ''}`)
          .replace(/^设备图库读取失败：(.+)；可点击“重新读取图库”。$/, (_, detail) =>
            `Could not read the device gallery: ${ENGLISH[detail] ?? detail} · Select Reload Gallery to retry.`)
          .replace(/^无法读取“(.+)”的设备图片预览：(.+)$/, (_, name, detail) =>
            `Could not preview “${name}”: ${ENGLISH[detail] ?? detail}`);
        if (translatedStatus !== normalized) node.nodeValue = value.replace(normalized, translatedStatus);
        return;
      }
      if (node.parentElement instanceof HTMLOptionElement) {
        const translatedOption = normalized
          .replace(/( dBm · )(开放|需认证)$/, (_, prefix, security) => prefix + ENGLISH[security])
          .replace(/^墨水屏底座 (\d+)$/, 'E-paper dock $1')
          .replace(/^已保存图片未在设备图库中找到（(\d+)）$/, 'Saved image not found in the device gallery ($1)');
        if (translatedOption !== normalized) node.nodeValue = value.replace(normalized, translatedOption);
      }
      let translatedDynamic = normalized;
      for (const [chinese, english] of [
        ['7.5 英寸 GDEY075T7 黑白四灰屏', '7.5-inch GDEY075T7 monochrome screen'],
        ['3.7 英寸 E6 六色屏', '3.7-inch E6 six-color screen'],
        ['黑白四阶灰度', 'four-level grayscale'],
        ['六色', 'six-color'],
      ]) translatedDynamic = translatedDynamic.replaceAll(chinese, english);
      if (translatedDynamic !== normalized) {
        node.nodeValue = value.replace(normalized, translatedDynamic);
      }
    }
    return;
  }
  if (!(node instanceof Element)) return;
  for (const attribute of ['aria-label', 'title', 'placeholder']) {
    const value = node.getAttribute(attribute);
    const translated = value ? ENGLISH_ATTRIBUTES[value] ?? ENGLISH[value] : undefined;
    if (translated) node.setAttribute(attribute, translated);
  }
  if (node instanceof HTMLImageElement) {
    const alt = node.getAttribute('alt');
    const translated = alt ? ENGLISH_ATTRIBUTES[alt] ?? ENGLISH[alt] : undefined;
    if (translated) node.alt = translated;
  }
}

export function localizeSubtree(root: ParentNode = document) {
  const walker = document.createTreeWalker(root, NodeFilter.SHOW_TEXT | NodeFilter.SHOW_ELEMENT);
  let node: Node | null = walker.currentNode;
  while (node) {
    translateNode(node);
    node = walker.nextNode();
  }
}

if (isEnglish) {
  localizeSubtree(document);
  const observer = new MutationObserver(records => {
    for (const record of records) {
      if (record.type === 'characterData') translateNode(record.target);
      else for (const added of Array.from(record.addedNodes)) {
        translateNode(added);
        if (added instanceof Element) localizeSubtree(added);
      }
    }
  });
  observer.observe(document.documentElement, {subtree: true, childList: true, characterData: true});
}
