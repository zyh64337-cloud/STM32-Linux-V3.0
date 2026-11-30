#define _DEFAULT_SOURCE         // 开启 Linux 扩展特性宏，使 usleep / cfmakeraw / localtime_r 在严格 C99 下无编译警告
#include <stdio.h>              // 标准输入输出: printf / snprintf / sscanf / perror
#include <stdlib.h>             // 标准工具库
#include <string.h>             // 字符串与内存操作: memset / strlen / strncmp / strchr
#include <unistd.h>             // Linux 系统调用: read / write / close / sleep / usleep
#include <fcntl.h>              // 文件打开标志: open / O_RDWR / O_NOCTTY / O_NDELAY
#include <errno.h>              // 系统错误码: errno / EINTR
#include <termios.h>            // Linux 串口终端控制结构体与波特率配置 API
#include <time.h>               // 时间处理: time / localtime_r / strftime
#include <signal.h>             // 信号处理: signal / SIGPIPE / SIG_IGN
#include <sys/socket.h>         // 网络套接字: socket / setsockopt / bind / listen / accept
#include <netinet/in.h>         // IPv4 地址结构体: sockaddr_in / INADDR_ANY / htons
#include <pthread.h>            // POSIX 多线程库: pthread_create / mutex / cond (编译需加 -lpthread)

/* ==================== 配置区域 ==================== */
#define SERIAL_PORT "/dev/ttyUSB0"  // 默认串口设备节点 (运行 run.sh 时会自动替换成实际设备如 /dev/ttyS0)
#define BAUD_RATE   B115200         // 串口波特率 115200 (必须与 STM32 端 usart_init(115200) 一致)
#define WEB_PORT    8080            // 内嵌 HTTP Web 服务监听端口
#define RB_SIZE     1024            // 环形缓冲区总容量 (1024 字节，实际最多存 1023 字节，留 1 字节区分空/满)
#define MAX_HISTORY 60              // 内存保存最近 60 个采样点 (供前端折线图绘制和 CSV 导出)
#define MAX_LOGS    24              // 内存保存最近 24 条系统事件日志 (供前端日志终端滚动展示)

/* ==================== 线程安全环形缓冲区 (生产者-消费者核心) ==================== */
typedef struct {
    char buffer[RB_SIZE];           // 底层字节数组，存放串口收到的原始数据流
    int head;                       // 写指针 (生产者往 head 写数据并向前推进)
    int tail;                       // 读指针 (消费者从 tail 取数据并向前推进)
    unsigned long drop_count;       // 缓冲区满时被迫丢弃的字节数统计 (正常应始终为 0)
    pthread_mutex_t lock;           // 互斥锁: 防止生产者与消费者同时修改 head/tail 发生数据竞争
    pthread_cond_t not_empty;       // 条件变量: 缓冲区为空时让消费者休眠，有新数据时唤醒，避免 CPU 空转
} RingBuffer;

/* ==================== 历史曲线与事件日志数据结构 ==================== */
typedef struct {
    char ts[16];                    // 采样时间戳字符串，如 "19:35:08"
    int temp;                       // 该时刻温度 (℃)
    int humi;                       // 该时刻湿度 (%RH)
    int light;                      // 该时刻光照强度 (Lx)
} HistoryPoint;

typedef struct {
    char ts[16];                    // 日志产生时间，如 "19:35:08"
    char tag[12];                   // 日志分类标签: "SYS" / "AI" / "CMD" / "ACK" / "WARN"
    char msg[96];                   // 日志具体内容
} LogEntry;

/* ==================== 全局共享状态 (跨线程访问，全部受 state_lock 互斥锁保护) ==================== */
typedef struct {
    int temp;                       // 最新温度值
    int humi;                       // 最新湿度值
    int light;                      // 最新光照值
    int has_data;                   // 标志位: 0=尚未收到过数据, 1=已收到过至少一帧 $ENV 数据
    int temp_min, temp_max;         // 运行期间记录到的最低/最高温度
    int humi_min, humi_max;         // 运行期间记录到的最低/最高湿度
    int light_min, light_max;       // 运行期间记录到的最低/最高光照

    int enable_auto_mode;           // 控制模式: 1=AI 自动光控托管, 0=用户手动接管
    int led_state;                  // 外接灯(PB12)当前状态: 0=熄灭, 1=点亮
    int led_ack_confirmed;          // 硬件闭环确认标志: 1=已收到 STM32 发回的 $ACK 确认, 0=等待确认
    int auto_last_cmd;              // AI 上一次自动发出的命令(-1=未发过, 0=关灯, 1=开灯)，防重复刷屏发命令

    int light_low_th;               // 滞回区间下限: 光照 < 此值时自动开灯 (默认 20，网页滑块可动态改)
    int light_high_th;              // 滞回区间上限: 光照 > 此值时自动关灯 (默认 35，网页滑块可动态改)
    int temp_alarm_th;              // 高温告警阈值: 温度 >= 此值时网页温度卡片变红报警 (默认 32)

    unsigned long rx_frames;        // 累计成功解析的 $ENV 数据帧总数
    unsigned long ack_frames;       // 累计收到的 STM32 $ACK 确认帧总数
    time_t start_time;              // 网关程序启动时的 Unix 时间戳 (用于计算运行时长 Uptime)
    time_t last_rx_time;            // 最近一次收到 STM32 数据的 Unix 时间戳 (超过 6 秒没数据判定离线)

    HistoryPoint history[MAX_HISTORY]; // 环形数组: 存最近 60 帧历史环境数据
    int hist_head;                     // 历史数组下一个写入位置
    int hist_count;                    // 当前已存有效历史点数 (最大 60)

    LogEntry logs[MAX_LOGS];           // 环形数组: 存最近 24 条事件日志
    int log_head;                      // 日志数组下一个写入位置
    int log_count;                     // 当前已存有效日志条数 (最大 24)
} GatewayState;

RingBuffer rb;                                              // 全局环形缓冲区实例
GatewayState g_state;                                       // 全局网关状态实例
pthread_mutex_t state_lock = PTHREAD_MUTEX_INITIALIZER;     // 保护 g_state 的静态初始化互斥锁
pthread_mutex_t serial_tx_lock = PTHREAD_MUTEX_INITIALIZER; // 保护串口发送(write)的互斥锁，防多线程写冲突
int serial_fd = -1;                                         // Linux 打开串口后返回的文件描述符 (-1 表示未打开)

/* ==================== 工具函数 ==================== */
// 获取当前系统本地时间，格式化为 "HH:MM:SS" 写入 buf
static void get_time_str(char *buf, size_t sz) {
    time_t now = time(NULL);                // 获取当前秒级时间戳
    struct tm tm_now;                       // 存放拆分后的年月日时分秒
    localtime_r(&now, &tm_now);             // 线程安全版本的时间转换函数 (后缀 _r 表示 reentrant 可重入)
    strftime(buf, sz, "%H:%M:%S", &tm_now); // 格式化成 "时:分:秒"
}

// 向环形日志数组追加一条记录 (注意: 调用前必须已经持有 state_lock 锁，防止重复加锁导致死锁)
static void add_log_locked(const char *tag, const char *msg) {
    LogEntry *e = &g_state.logs[g_state.log_head];  // 取出当前待写入槽位指针
    get_time_str(e->ts, sizeof(e->ts));             // 填写入时间戳
    snprintf(e->tag, sizeof(e->tag), "%s", tag);    // 安全拷贝标签 (自动截断防缓冲区溢出)
    snprintf(e->msg, sizeof(e->msg), "%s", msg);    // 安全拷贝日志消息
    g_state.log_head = (g_state.log_head + 1) % MAX_LOGS; // 写指针环形递增，满 24 条后自动覆盖最旧的
    if (g_state.log_count < MAX_LOGS) g_state.log_count++; // 有效条数上限为 MAX_LOGS
}

// 带锁版本的日志写入包装函数 (供尚未加锁的地方直接安全调用)
static void add_log(const char *tag, const char *msg) {
    pthread_mutex_lock(&state_lock);        // 加锁
    add_log_locked(tag, msg);               // 写入日志
    pthread_mutex_unlock(&state_lock);      // 解锁
}

// 线程安全的串口命令发送函数 (Web 线程手动控灯 + 消费者线程 AI 控灯都会调它，加锁防止两帧字节混在一起)
static int serial_send_cmd(const char *cmd) {
    int ret = -1;
    pthread_mutex_lock(&serial_tx_lock);    // 独占串口发送权
    if (serial_fd != -1) {                  // 确认串口已成功打开
        size_t len = strlen(cmd);           // 计算命令字节长度
        ret = (int)write(serial_fd, cmd, len); // 写入串口发送给 STM32
    }
    pthread_mutex_unlock(&serial_tx_lock);  // 释放串口发送权
    return ret;
}

// 循环写完所有字节到 TCP Socket (一次 write 可能只发出一部分大网页数据，必须循环发完防止截断)
static void send_all(int sock, const char *data, size_t len) {
    size_t sent = 0;                        // 记录已成功发送的字节数
    while (sent < len) {                    // 只要还有没发完的数据就继续
        ssize_t n = write(sock, data + sent, len - sent); // 发送剩余片段
        if (n <= 0) {                       // 发生错误或对端关闭连接
            if (n < 0 && errno == EINTR) continue; // 若只是被信号短暂打断则重试
            break;                          // 真正断开或出错，退出循环
        }
        sent += (size_t)n;                  // 累加已发送字节数
    }
}

// 拼装标准 HTTP/1.1 响应头并把响应体发给浏览器
static void send_http(int sock, const char *content_type, const char *body, size_t body_len, const char *extra_hdr) {
    char header[512];
    int hlen = snprintf(header, sizeof(header),
        "HTTP/1.1 200 OK\r\n"               // 状态行: 200 成功
        "Content-Type: %s\r\n"              // 告诉浏览器内容类型 (HTML / JSON / CSV / 纯文本)
        "Content-Length: %zu\r\n"           // 精确告知响应体字节长度，浏览器收齐立即渲染不卡顿
        "Cache-Control: no-cache\r\n"       // 禁止浏览器缓存，保证每次轮询拿到最新实时数据
        "Connection: close\r\n"             // 短连接: 发完立刻关闭 Socket，避免占满单线程连接
        "%s"                                // 可选附加头 (如 CSV 下载的 Content-Disposition)
        "\r\n",                             // HTTP 协议规定: 响应头和响应体之间必须有一个空行
        content_type, body_len, extra_hdr ? extra_hdr : "");
    send_all(sock, header, (size_t)hlen);   // 先发 HTTP 响应头
    send_all(sock, body, body_len);         // 再发 HTTP 响应体
}

/* ==================== 环形缓冲区核心操作 (面试高频必背) ==================== */
// 初始化环形缓冲区: 读写指针归零，初始化 POSIX 互斥锁与条件变量
void rb_init(RingBuffer *r) {
    r->head = 0;                            // 写指针归 0
    r->tail = 0;                            // 读指针归 0
    r->drop_count = 0;                      // 丢包计数归 0
    pthread_mutex_init(&r->lock, NULL);     // 初始化互斥锁 (来自 <pthread.h>)
    pthread_cond_init(&r->not_empty, NULL); // 初始化条件变量 (来自 <pthread.h>)
}

// 【生产者调用】往环形缓冲区写入 1 个字节
void rb_put(RingBuffer *r, char c) {
    pthread_mutex_lock(&r->lock);           // 上锁保护共享读写指针
    int next = (r->head + 1) % RB_SIZE;     // 计算下一个写位置，到达 1023 后取模回到 0 形成“环形”
    if (next != r->tail) {                  // 判满条件: 下一个写位置不等于读指针说明没满 (牺牲 1 字节区分空/满)
        r->buffer[r->head] = c;             // 写入字节
        r->head = next;                     // 移动写指针
        pthread_cond_signal(&r->not_empty); // 发出信号唤醒可能正在休眠等待数据的消费者线程
    } else {
        r->drop_count++;                    // 缓冲区满了只能丢弃该字节，并记录丢包次数
    }
    pthread_mutex_unlock(&r->lock);         // 解锁
}

// 【消费者调用】从环形缓冲区取出 1 个字节 (空时自动阻塞休眠，不耗 CPU)
char rb_get(RingBuffer *r) {
    pthread_mutex_lock(&r->lock);           // 上锁
    while (r->head == r->tail) {            // 判空条件: head==tail 为空。必须用 while 而非 if，防止操作系统“虚假唤醒”！
        pthread_cond_wait(&r->not_empty, &r->lock); // 原子性地释放锁并休眠；被唤醒后会自动重新拿回锁再检查 while 条件
    }
    char c = r->buffer[r->tail];            // 取出 1 个字节
    r->tail = (r->tail + 1) % RB_SIZE;      // 读指针环形前移
    pthread_mutex_unlock(&r->lock);         // 解锁
    return c;                               // 返回取出的字节
}

/* ==================== Linux 串口初始化 (原始模式防流控阻塞) ==================== */
int open_serial(const char *device) {
    // O_RDWR: 可读可写 | O_NOCTTY: 不把串口当成控制终端(防止收到 Ctrl+C 杀掉程序) | O_NDELAY: 非阻塞打开
    int fd = open(device, O_RDWR | O_NOCTTY | O_NDELAY);
    if (fd == -1) {
        perror("无法打开串口");              // 打印系统具体错误原因 (如权限不足或设备不存在)
        return -1;
    }
    struct termios options;                 // Linux 串口属性配置结构体
    tcgetattr(fd, &options);                // 先读取串口当前默认参数
    cfmakeraw(&options);                    // 设为“原始字节流模式”(关回显、关行缓冲、关特殊字符转义、关软件流控)
    cfsetispeed(&options, BAUD_RATE);       // 设置输入(接收)波特率为 115200
    cfsetospeed(&options, BAUD_RATE);       // 设置输出(发送)波特率为 115200
    options.c_cflag |= (CLOCAL | CREAD);    // CLOCAL: 忽略调制解调器状态线 | CREAD: 使能串口接收器
    options.c_cflag &= ~PARENB;             // 关闭奇偶校验位 (N)
    options.c_cflag &= ~CSTOPB;             // 1 位停止位 (1)
    options.c_cflag &= ~CSIZE;              // 先清零数据位掩码
    options.c_cflag |= CS8;                 // 设为 8 位数据位 (8) -> 合起来即标准 115200, 8N1
    options.c_cflag &= ~CRTSCTS;            // 关闭硬件流控 (RTS/CTS)
    tcflush(fd, TCIFLUSH);                  // 清空内核串口接收缓存里残留的旧乱码
    tcsetattr(fd, TCSANOW, &options);       // TCSANOW: 参数立刻生效
    return fd;                              // 返回串口文件描述符
}

/* ==================== 内嵌工业级 IoT 驾驶舱前端 UI (C 常量字符串，浏览器访问 "/" 时原样下发) ==================== */
/* 前端结构总览:
 *   1) <style>...</style> : 暗黑科技感 CSS 样式 (毛玻璃卡片、渐变进度条、呼吸灯动画、手机自适应网格)
 *   2) <body>...</body>   : HTML 页面骨架 (顶栏状态 -> 温湿度光照3卡片 -> 左侧Canvas折线图+右侧控制与滑块 -> 底部事件日志)
 *   3) <script>...</script>: 前端 JS 逻辑:
 *        - setInterval(poll, 1000) 每秒 fetch('/api/status') 拉取 JSON 刷新全部数字、灯泡、日志和折线图
 *        - sendCmd('/led_on' | '/led_off' | '/auto_on') 发送 POST 指令控制 STM32
 *        - applyThreshold() 把网页 3 个滑块的值通过 POST /threshold 下发给网关动态修改滞回阈值
 *        - drawChart(hist) 使用原生 HTML5 Canvas 绘制最近 60 帧温度/湿度/光照三色折线图
 */
static const char DASHBOARD_HTML[] =
"<!DOCTYPE html><html lang='zh-CN'><head><meta charset='utf-8'>"                                                    // HTML5 文档声明 + UTF-8 编码
"<meta name='viewport' content='width=device-width,initial-scale=1'>"                                               // 移动端屏幕自适应视口
"<title>Smart Edge Gateway V3.0</title>"                                                                            // 浏览器标签页标题
"<style>"                                                                                                           // --- CSS 样式开始 ---
":root{--bg:#070d19;--card:rgba(17,27,46,0.78);--border:rgba(148,163,184,0.16);--text:#e2e8f0;--muted:#94a3b8;--cyan:#22d3ee;--orange:#fb923c;--blue:#38bdf8;--amber:#fbbf24;--green:#34d399;--red:#f87171;}" // 定义全局主题配色变量
"*{box-sizing:border-box;margin:0;padding:0;}"                                                                      // 清零默认内外边距
"body{background:radial-gradient(circle at 15% 10%,#172554 0%,#070d19 48%,#030712 100%);color:var(--text);font-family:-apple-system,BlinkMacSystemFont,'Segoe UI','PingFang SC','Microsoft YaHei',sans-serif;min-height:100vh;padding:22px;}" // 深空径向渐变背景
".wrap{max-width:1240px;margin:0 auto;}"                                                                            // 页面主容器居中，最大宽 1240px
".topbar{display:flex;flex-wrap:wrap;align-items:center;justify-content:space-between;gap:14px;background:var(--card);border:1px solid var(--border);backdrop-filter:blur(12px);border-radius:16px;padding:16px 22px;margin-bottom:20px;box-shadow:0 10px 30px rgba(0,0,0,0.35);}" // 顶部毛玻璃导航栏
".brand{display:flex;align-items:center;gap:12px;}"
".logo{width:40px;height:40px;border-radius:12px;background:linear-gradient(135deg,#06b6d4,#3b82f6);display:grid;place-items:center;font-weight:800;font-size:18px;box-shadow:0 0 20px rgba(6,182,212,0.45);}" // 左上角霓虹 Logo
".brand h1{font-size:20px;letter-spacing:0.4px;}.brand p{font-size:12px;color:var(--muted);margin-top:2px;}"
".meta{display:flex;flex-wrap:wrap;align-items:center;gap:10px;font-size:13px;}"
".pill{display:inline-flex;align-items:center;gap:7px;padding:6px 12px;border-radius:999px;background:rgba(15,23,42,0.85);border:1px solid var(--border);color:var(--muted);}" // 顶部状态胶囊样式
".dot{width:9px;height:9px;border-radius:50%;background:var(--red);box-shadow:0 0 10px var(--red);}"                 // 离线红点
".dot.on{background:var(--green);box-shadow:0 0 12px var(--green);animation:pulse 1.8s infinite;}"                  // 在线绿色呼吸脉冲灯
"@keyframes pulse{0%,100%{opacity:1;transform:scale(1);}50%{opacity:.45;transform:scale(1.25);}}"                   // 呼吸灯缩放动画关键帧
".btn-sm{padding:7px 14px;border-radius:10px;border:1px solid rgba(34,211,238,0.35);background:rgba(34,211,238,0.12);color:var(--cyan);cursor:pointer;font-size:13px;font-weight:600;text-decoration:none;transition:.2s;}" // 顶部/日志小按钮
".btn-sm:hover{background:rgba(34,211,238,0.24);transform:translateY(-1px);}"
".cards{display:grid;grid-template-columns:repeat(3,1fr);gap:18px;margin-bottom:20px;}"                             // 温/湿/光三列等宽网格
".card{background:var(--card);border:1px solid var(--border);border-radius:16px;padding:20px;position:relative;overflow:hidden;box-shadow:0 8px 24px rgba(0,0,0,0.28);transition:.25s;}" // 单个指标卡片
".card.alarm{border-color:rgba(248,113,113,0.75);box-shadow:0 0 24px rgba(248,113,113,0.25);}"                      // 高温告警时红色发光边框
".card-top{display:flex;justify-content:space-between;align-items:center;margin-bottom:10px;}"
".card-title{font-size:13px;color:var(--muted);font-weight:600;letter-spacing:.6px;}"
".badge{font-size:11px;padding:3px 9px;border-radius:999px;background:rgba(148,163,184,0.15);color:var(--text);}"   // 状态小徽章
".badge.ok{background:rgba(52,211,153,0.18);color:var(--green);}"                                                   // 绿色正常徽章
".badge.warn{background:rgba(248,113,113,0.22);color:var(--red);}"                                                  // 红色告警徽章
".val-row{display:flex;align-items:baseline;gap:6px;margin:6px 0 14px;}"
".val{font-size:44px;font-weight:800;line-height:1;font-variant-numeric:tabular-nums;}"                             // 等宽数字防止跳动
".unit{font-size:16px;color:var(--muted);}"
".c-temp{color:var(--orange);}.c-humi{color:var(--blue);}.c-light{color:var(--amber);}"                             // 三种指标专属颜色
".bar{height:7px;border-radius:999px;background:rgba(148,163,184,0.15);overflow:hidden;margin-bottom:10px;}"        // 进度条底槽
".bar-fill{height:100%;border-radius:999px;transition:width .4s ease;}"                                             // 进度条平滑过渡填充
".f-temp{background:linear-gradient(90deg,#facc15,#f97316,#ef4444);}"
".f-humi{background:linear-gradient(90deg,#38bdf8,#2563eb);}"
".f-light{background:linear-gradient(90deg,#64748b,#fbbf24,#fef08a);}"
".minmax{display:flex;justify-content:space-between;font-size:12px;color:var(--muted);}"                            // 卡片底部最低/最高极值行
".main-grid{display:grid;grid-template-columns:1.65fr 1fr;gap:18px;margin-bottom:20px;}"                            // 中间区: 左宽折线图 + 右控制面板
".panel{background:var(--card);border:1px solid var(--border);border-radius:16px;padding:20px;box-shadow:0 8px 24px rgba(0,0,0,0.28);}"
".panel-hd{display:flex;justify-content:space-between;align-items:center;margin-bottom:14px;flex-wrap:wrap;gap:8px;}"
".panel-hd h2{font-size:15px;font-weight:700;}"
".legend{display:flex;gap:14px;font-size:12px;color:var(--muted);}"                                                 // 折线图图例
".legend span{display:inline-flex;align-items:center;gap:5px;cursor:pointer;user-select:none;}"
".lg-dot{width:10px;height:10px;border-radius:3px;}"
"canvas{width:100%;height:260px;display:block;}"                                                                    // 折线图画布尺寸
".lamp-box{display:flex;align-items:center;gap:16px;padding:14px;border-radius:14px;background:rgba(15,23,42,0.7);border:1px solid var(--border);margin-bottom:16px;}" // 灯泡状态框
".bulb{width:54px;height:54px;border-radius:50%;display:grid;place-items:center;font-size:26px;background:#1e293b;border:2px solid #334155;transition:.3s;}" // 熄灭态灯泡
".bulb.lit{background:radial-gradient(circle,#fef08a 0%,#f59e0b 70%);border-color:#fde047;box-shadow:0 0 28px rgba(250,204,21,0.75);}" // 点亮态发光灯泡
".lamp-info h3{font-size:16px;margin-bottom:4px;}.lamp-info p{font-size:12px;color:var(--muted);}"
".ctrl-btns{display:grid;grid-template-columns:repeat(3,1fr);gap:10px;margin-bottom:18px;}"                         // 开灯/关灯/AI 三按钮排布
".cbtn{padding:11px 8px;border-radius:11px;border:1px solid var(--border);background:rgba(15,23,42,0.85);color:var(--text);font-size:13px;font-weight:700;cursor:pointer;transition:.2s;}"
".cbtn:hover{transform:translateY(-1px);border-color:rgba(255,255,255,0.35);}"
".cbtn.on-act{background:linear-gradient(135deg,#f59e0b,#ea580c);border-color:transparent;color:#fff;box-shadow:0 4px 16px rgba(234,88,12,0.4);}"   // 开灯激活态
".cbtn.off-act{background:linear-gradient(135deg,#475569,#334155);border-color:#64748b;color:#fff;}"                                                // 关灯激活态
".cbtn.auto-act{background:linear-gradient(135deg,#06b6d4,#2563eb);border-color:transparent;color:#fff;box-shadow:0 4px 16px rgba(6,182,212,0.4);}" // AI托管激活态
".slider-grp{margin-bottom:12px;}"                                                                                  // 阈值滑动条组
".slider-lbl{display:flex;justify-content:space-between;font-size:12px;color:var(--muted);margin-bottom:5px;}"
".slider-lbl b{color:var(--text);}"
"input[type=range]{width:100%;accent-color:#22d3ee;cursor:pointer;}"
".apply-btn{width:100%;padding:10px;border-radius:10px;border:none;background:linear-gradient(90deg,#0891b2,#2563eb);color:#fff;font-weight:700;font-size:13px;cursor:pointer;margin-top:4px;transition:.2s;}" // 应用策略大按钮
".apply-btn:hover{opacity:.92;}"
".log-box{background:rgba(2,6,23,0.85);border:1px solid var(--border);border-radius:12px;padding:12px 14px;height:170px;overflow-y:auto;font-family:'Cascadia Code','Consolas',monospace;font-size:12px;line-height:1.7;}" // 底部仿真终端日志区
".log-row{display:flex;gap:10px;border-bottom:1px dashed rgba(148,163,184,0.08);padding:2px 0;}"
".l-ts{color:#64748b;}.l-tag{font-weight:700;min-width:48px;}"
".t-AI{color:var(--cyan);}.t-CMD{color:var(--amber);}.t-ACK{color:var(--green);}.t-SYS{color:#a78bfa;}.t-WARN{color:var(--red);}" // 5 种日志标签配色
"@media(max-width:900px){.cards,.main-grid{grid-template-columns:1fr;}}"                                            // 窄屏/手机自动切单列布局
"</style></head><body><div class='wrap'>"                                                                           // --- HTML 主体开始 ---
"<div class='topbar'>"                                                                                              // 1. 顶部栏: 标题 + 在线心跳 + 收包/丢包 + CSV导出
"  <div class='brand'><div class='logo'>IoT</div><div><h1>STM32 + Linux 智能边缘网关 V3.0</h1><p>FreeRTOS 多任务采集 · POSIX 线程安全 RingBuffer · 闭环 ACK 边缘控制</p></div></div>"
"  <div class='meta'>"
"    <div class='pill'><span id='online-dot' class='dot'></span><span id='online-txt'>等待连接...</span></div>"
"    <div class='pill'>收包 <b id='rx-cnt' style='color:#e2e8f0'>0</b> · 丢包 <b id='drop-cnt' style='color:#34d399'>0</b></div>"
"    <div class='pill'>运行 <b id='uptime' style='color:#e2e8f0'>0s</b></div>"
"    <a class='btn-sm' href='/export.csv'>⬇ 导出 CSV</a>"
"  </div>"
"</div>"
"<div class='cards'>"                                                                                               // 2. 三个实时传感器卡片
"  <div id='card-t' class='card'><div class='card-top'><span class='card-title'>ENVIRONMENT TEMP · 温度</span><span id='badge-t' class='badge ok'>正常</span></div><div class='val-row'><span id='v-t' class='val c-temp'>--</span><span class='unit'>℃</span></div><div class='bar'><div id='b-t' class='bar-fill f-temp' style='width:0%'></div></div><div class='minmax'><span>最低 <b id='min-t'>--</b>℃</span><span>最高 <b id='max-t'>--</b>℃</span></div></div>"
"  <div class='card'><div class='card-top'><span class='card-title'>RELATIVE HUMIDITY · 湿度</span><span id='badge-h' class='badge ok'>舒适</span></div><div class='val-row'><span id='v-h' class='val c-humi'>--</span><span class='unit'>%RH</span></div><div class='bar'><div id='b-h' class='bar-fill f-humi' style='width:0%'></div></div><div class='minmax'><span>最低 <b id='min-h'>--</b>%</span><span>最高 <b id='max-h'>--</b>%</span></div></div>"
"  <div class='card'><div class='card-top'><span class='card-title'>AMBIENT LIGHT · 光照强度</span><span id='badge-l' class='badge'>--</span></div><div class='val-row'><span id='v-l' class='val c-light'>--</span><span class='unit'>Lx</span></div><div class='bar'><div id='b-l' class='bar-fill f-light' style='width:0%'></div></div><div class='minmax'><span>最低 <b id='min-l'>--</b> Lx</span><span>最高 <b id='max-l'>--</b> Lx</span></div></div>"
"</div>"
"<div class='main-grid'>"                                                                                           // 3. 中间主区域
"  <div class='panel'>"                                                                                             // 左侧: 实时曲线画布 + 可点击开关图例
"    <div class='panel-hd'><h2>📈 实时环境趋势监测（最近 60 帧）</h2><div class='legend'>"
"      <span onclick='toggleLine(0)'><i class='lg-dot' style='background:#fb923c'></i>温度</span>"
"      <span onclick='toggleLine(1)'><i class='lg-dot' style='background:#38bdf8'></i>湿度</span>"
"      <span onclick='toggleLine(2)'><i class='lg-dot' style='background:#fbbf24'></i>光照</span>"
"    </div></div>"
"    <canvas id='chart'></canvas>"
"  </div>"
"  <div class='panel'>"                                                                                             // 右侧: 灯泡状态 + 3个控制按钮 + 3个阈值滑块
"    <div class='panel-hd'><h2>🎛️ 设备控制与边缘计算策略</h2><span id='mode-pill' class='badge ok'>🤖 AI 自动托管</span></div>"
"    <div class='lamp-box'>"
"      <div id='bulb' class='bulb'>💡</div>"
"      <div class='lamp-info'><h3 id='led-txt'>外接灯 (PB12): 熄灭</h3><p id='ack-txt'>等待 STM32 $ACK 硬件状态同步...</p></div>"
"    </div>"
"    <div class='ctrl-btns'>"
"      <button id='btn-on' class='cbtn' onclick=\"sendCmd('/led_on')\">☀️ 强制开灯</button>"
"      <button id='btn-off' class='cbtn' onclick=\"sendCmd('/led_off')\">🌙 强制关灯</button>"
"      <button id='btn-auto' class='cbtn auto-act' onclick=\"sendCmd('/auto_on')\">🤖 AI 托管</button>"
"    </div>"
"    <div class='slider-grp'><div class='slider-lbl'><span>天黑自动开灯阈值 (光照 &lt; 此值开灯)</span><b><span id='lbl-low'>20</span> Lx</b></div><input id='sl-low' type='range' min='5' max='85' value='20' oninput=\"document.getElementById('lbl-low').innerText=this.value\"></div>"
"    <div class='slider-grp'><div class='slider-lbl'><span>天亮自动关灯阈值 (光照 &gt; 此值关灯)</span><b><span id='lbl-high'>35</span> Lx</b></div><input id='sl-high' type='range' min='10' max='95' value='35' oninput=\"document.getElementById('lbl-high').innerText=this.value\"></div>"
"    <div class='slider-grp'><div class='slider-lbl'><span>高温异常告警阈值 (温度 &ge; 此值变红)</span><b><span id='lbl-temp'>32</span> ℃</b></div><input id='sl-temp' type='range' min='20' max='50' value='32' oninput=\"document.getElementById('lbl-temp').innerText=this.value\"></div>"
"    <button class='apply-btn' onclick='applyThreshold()'>💾 应用策略到边缘网关</button>"
"  </div>"
"</div>"
"<div class='panel'>"                                                                                               // 4. 底部: 事件日志终端
"  <div class='panel-hd'><h2>🖥️ 边缘网关实时事件日志 (FSM / AI / ACK)</h2><button class='btn-sm' onclick=\"sendCmd('/reset_stats')\">清空历史与极值</button></div>"
"  <div id='logs' class='log-box'></div>"
"</div></div>"
"<script>"                                                                                                          // --- 前端 JS 脚本开始 ---
"let showLine=[true,true,true], syncedSliders=false;"                                                               // 控制 3 条曲线显示开关; 标记滑块是否已从后端同步初值
"function toggleLine(i){showLine[i]=!showLine[i];}"                                                                 // 点击图例隐藏或显示某一条曲线
"function sendCmd(url){fetch(url,{method:'POST'}).then(()=>poll());}"                                               // 向网关发送 POST 控制请求，完成后立刻刷新界面
"function applyThreshold(){"                                                                                        // 提交 3 个滑块阈值到后端 /threshold 接口
"  let lo=parseInt(document.getElementById('sl-low').value);"
"  let hi=parseInt(document.getElementById('sl-high').value);"
"  let tp=parseInt(document.getElementById('sl-temp').value);"
"  if(hi<=lo){hi=Math.min(98,lo+5);document.getElementById('sl-high').value=hi;document.getElementById('lbl-high').innerText=hi;}" // 保证关灯阈值严格大于开灯阈值，保留滞回死区
"  fetch('/threshold?low='+lo+'&high='+hi+'&temp='+tp,{method:'POST'}).then(()=>poll());"
"}"
"function fmtTime(s){let h=Math.floor(s/3600),m=Math.floor((s%3600)/60),sec=s%60;return (h?h+'h ':'')+(m?m+'m ':'')+sec+'s';}" // 秒数转为 "Xh Ym Zs"
"function drawChart(hist){"                                                                                         // 原生 Canvas 实时三曲线绘图函数
"  const c=document.getElementById('chart');const dpr=window.devicePixelRatio||1;"                                  // 获取高分屏缩放比 DPR，防止折线发虚
"  const w=c.clientWidth,h=c.clientHeight;c.width=w*dpr;c.height=h*dpr;"                                            // 按物理像素尺寸初始化画布
"  const ctx=c.getContext('2d');ctx.scale(dpr,dpr);ctx.clearRect(0,0,w,h);"
"  const padL=36,padR=14,padT=14,padB=26,cw=w-padL-padR,ch=h-padT-padB;"                                            // 计算绘图区边距与宽高
"  ctx.strokeStyle='rgba(148,163,184,0.14)';ctx.fillStyle='#64748b';ctx.font='11px sans-serif';"
"  for(let i=0;i<=4;i++){let y=padT+ch*i/4;ctx.beginPath();ctx.moveTo(padL,y);ctx.lineTo(w-padR,y);ctx.stroke();ctx.fillText(100-i*25,6,y+4);}" // 画 0/25/50/75/100 五条水平参考线
"  if(!hist||hist.length<2){ctx.fillStyle='#94a3b8';ctx.font='13px sans-serif';ctx.fillText('等待 STM32 采集数据绘图中...',padL+20,padT+ch/2);return;}"
"  const series=[{k:'t',col:'#fb923c',bg:'rgba(251,146,60,0.14)'},{k:'h',col:'#38bdf8',bg:'rgba(56,189,248,0.12)'},{k:'l',col:'#fbbf24',bg:'rgba(251,191,36,0.12)'}];" // 三条曲线配色定义
"  series.forEach((s,si)=>{if(!showLine[si])return;ctx.beginPath();"                                                // 依次绘制每条折线及其半透明面积填充
"    hist.forEach((p,idx)=>{let x=padL+cw*idx/(hist.length-1);let v=Math.max(0,Math.min(100,p[s.k]));let y=padT+ch*(1-v/100);if(idx===0)ctx.moveTo(x,y);else ctx.lineTo(x,y);});"
"    ctx.strokeStyle=s.col;ctx.lineWidth=2.4;ctx.stroke();"
"    ctx.lineTo(padL+cw,padT+ch);ctx.lineTo(padL,padT+ch);ctx.closePath();ctx.fillStyle=s.bg;ctx.fill();"
"  });"
"  ctx.fillStyle='#64748b';ctx.font='11px monospace';"                                                               // 在 X 轴均匀标注 5 个时间戳
"  let step=Math.max(1,Math.floor(hist.length/5));"
"  for(let i=0;i<hist.length;i+=step){let x=padL+cw*i/(hist.length-1);ctx.fillText(hist[i].ts,Math.min(x-20,w-58),h-6);}"
"}"
"function poll(){"                                                                                                  // 每秒执行一次: 拉取后端 /api/status JSON 并更新整个页面
"  fetch('/api/status').then(r=>r.json()).then(d=>{"
"    let dot=document.getElementById('online-dot'),otxt=document.getElementById('online-txt');"
"    if(d.online){dot.className='dot on';otxt.innerText='STM32 在线';otxt.style.color='#34d399';}"                   // 更新在线/离线指示灯
"    else{dot.className='dot';otxt.innerText='STM32 离线 / 等待数据';otxt.style.color='#f87171';}"
"    document.getElementById('rx-cnt').innerText=d.rx_frames;"                                                      // 更新总收包数
"    document.getElementById('drop-cnt').innerText=d.drop_count;"                                                   // 更新环形缓冲丢包数
"    document.getElementById('uptime').innerText=fmtTime(d.uptime);"                                                // 更新运行时长
"    if(d.has_data){"                                                                                               // 收到过数据时刷新温湿度光照卡片
"      document.getElementById('v-t').innerText=d.temp;document.getElementById('v-h').innerText=d.humi;document.getElementById('v-l').innerText=d.light;"
"      document.getElementById('b-t').style.width=Math.min(100,Math.max(0,d.temp*2))+'%';"                          // 温度进度条 (0~50℃ 映射到 0~100%)
"      document.getElementById('b-h').style.width=Math.min(100,Math.max(0,d.humi))+'%';"                            // 湿度进度条
"      document.getElementById('b-l').style.width=Math.min(100,Math.max(0,d.light))+'%';"                           // 光照进度条
"      document.getElementById('min-t').innerText=d.temp_min;document.getElementById('max-t').innerText=d.temp_max;"
"      document.getElementById('min-h').innerText=d.humi_min;document.getElementById('max-h').innerText=d.humi_max;"
"      document.getElementById('min-l').innerText=d.light_min;document.getElementById('max-l').innerText=d.light_max;"
"      let ct=document.getElementById('card-t'),bt=document.getElementById('badge-t');"
"      if(d.temp>=d.temp_alarm){ct.className='card alarm';bt.className='badge warn';bt.innerText='🔥 高温告警';}"   // 超温变红告警
"      else{ct.className='card';bt.className='badge ok';bt.innerText='正常';}"
"      let bl=document.getElementById('badge-l');"
"      if(d.light<d.light_low){bl.className='badge warn';bl.innerText='🌙 暗光区间';}"                              // 标示当前处于滞回哪一段
"      else if(d.light>d.light_high){bl.className='badge ok';bl.innerText='☀️ 充足光照';}"
"      else{bl.className='badge';bl.innerText='🌤️ 滞回保持区';}"
"    }"
"    let mp=document.getElementById('mode-pill');"                                                                  // 刷新 AI/手动 模式徽章
"    mp.innerText=d.auto_mode?'🤖 AI 自动托管':'🕹️ 手动接管中';"
"    mp.className=d.auto_mode?'badge ok':'badge warn';"
"    document.getElementById('bulb').className=d.led_state?'bulb lit':'bulb';"                                      // 刷新灯泡亮灭特效
"    document.getElementById('led-txt').innerText='外接灯 (PB12): '+(d.led_state?'已开启 (ON)':'已关闭 (OFF)');"
"    document.getElementById('ack-txt').innerText=d.led_ack?('✅ 已收到 STM32 $ACK 硬件闭环确认 (共 '+d.ack_frames+' 次)'):'待硬件执行回执 (当前显示网关预期状态)';"
"    document.getElementById('btn-on').className=(!d.auto_mode&&d.led_state)?'cbtn on-act':'cbtn';"                 // 高亮当前生效的控制按钮
"    document.getElementById('btn-off').className=(!d.auto_mode&&!d.led_state)?'cbtn off-act':'cbtn';"
"    document.getElementById('btn-auto').className=d.auto_mode?'cbtn auto-act':'cbtn';"
"    if(!syncedSliders){syncedSliders=true;"                                                                        // 页面首次加载时把后端阈值同步到 3 个滑块
"      document.getElementById('sl-low').value=d.light_low;document.getElementById('lbl-low').innerText=d.light_low;"
"      document.getElementById('sl-high').value=d.light_high;document.getElementById('lbl-high').innerText=d.light_high;"
"      document.getElementById('sl-temp').value=d.temp_alarm;document.getElementById('lbl-temp').innerText=d.temp_alarm;"
"    }"
"    drawChart(d.history);"                                                                                         // 重绘 60 帧趋势图
"    let lb=document.getElementById('logs');"                                                                       // 渲染事件日志列表
"    lb.innerHTML=d.logs.map(x=>\"<div class='log-row'><span class='l-ts'>\"+x.ts+\"</span><span class='l-tag t-\"+x.tag+\"'>[\"+x.tag+\"]</span><span>\"+x.msg+\"</span></div>\").join('');"
"  }).catch(()=>{});"
"}"
"poll();setInterval(poll,1000);"                                                                                    // 立即拉一次，此后每 1000ms 定时轮询
"</script></body></html>";

/* ==================== 构造 JSON 与 CSV 响应 ==================== */
// 把全局状态、历史 60 点数组、近 24 条日志全部打包成标准 JSON 字符串写入 out
static int build_status_json(char *out, size_t out_sz) {
    pthread_mutex_lock(&state_lock);        // 加状态锁，保证读到的是同一时刻的一致快照
    time_t now = time(NULL);                // 当前时间
    // 心跳超时检测: 如果曾收到过数据且距离上次收包 <= 6 秒，判定 STM32 在线，否则判定离线
    int online = (g_state.last_rx_time > 0 && (now - g_state.last_rx_time) <= 6) ? 1 : 0;
    long uptime = (long)(now - g_state.start_time); // 计算网关已运行秒数

    pthread_mutex_lock(&rb.lock);           // 短暂加环形缓冲锁，读取丢包统计
    unsigned long drops = rb.drop_count;
    pthread_mutex_unlock(&rb.lock);

    // 拼接基础字段 JSON 头部
    int pos = snprintf(out, out_sz,
        "{\"online\":%d,\"uptime\":%ld,\"rx_frames\":%lu,\"ack_frames\":%lu,\"drop_count\":%lu,"
        "\"has_data\":%d,\"temp\":%d,\"humi\":%d,\"light\":%d,"
        "\"temp_min\":%d,\"temp_max\":%d,\"humi_min\":%d,\"humi_max\":%d,\"light_min\":%d,\"light_max\":%d,"
        "\"auto_mode\":%d,\"led_state\":%d,\"led_ack\":%d,"
        "\"light_low\":%d,\"light_high\":%d,\"temp_alarm\":%d,\"history\":[",
        online, uptime, g_state.rx_frames, g_state.ack_frames, drops,
        g_state.has_data, g_state.temp, g_state.humi, g_state.light,
        g_state.temp_min, g_state.temp_max, g_state.humi_min, g_state.humi_max, g_state.light_min, g_state.light_max,
        g_state.enable_auto_mode, g_state.led_state, g_state.led_ack_confirmed,
        g_state.light_low_th, g_state.light_high_th, g_state.temp_alarm_th);

    // 按时间从旧到新遍历环形历史数组，拼接 history JSON 数组
    int start = (g_state.hist_count < MAX_HISTORY) ? 0 : g_state.hist_head; // 未满从 0 开始，满了从最旧点 hist_head 开始
    for (int i = 0; i < g_state.hist_count && pos < (int)out_sz - 256; i++) {
        int idx = (start + i) % MAX_HISTORY; // 环形下标计算
        HistoryPoint *p = &g_state.history[idx];
        pos += snprintf(out + pos, out_sz - (size_t)pos, "%s{\"ts\":\"%s\",\"t\":%d,\"h\":%d,\"l\":%d}",
            (i > 0) ? "," : "", p->ts, p->temp, p->humi, p->light);
    }
    pos += snprintf(out + pos, out_sz - (size_t)pos, "],\"logs\":[");

    // 按时间从新到旧倒序遍历日志数组 (让最新事件显示在前端日志框最顶部)
    for (int i = 0; i < g_state.log_count && pos < (int)out_sz - 192; i++) {
        int idx = (g_state.log_head - 1 - i + MAX_LOGS) % MAX_LOGS; // +MAX_LOGS 防止负数取模越界
        LogEntry *e = &g_state.logs[idx];
        pos += snprintf(out + pos, out_sz - (size_t)pos, "%s{\"ts\":\"%s\",\"tag\":\"%s\",\"msg\":\"%s\"}",
            (i > 0) ? "," : "", e->ts, e->tag, e->msg);
    }
    pos += snprintf(out + pos, out_sz - (size_t)pos, "]}"); // 闭合整个 JSON 对象

    pthread_mutex_unlock(&state_lock);      // 释放状态锁
    return pos;                             // 返回生成的 JSON 总字节数
}

// 将历史采样数组生成 CSV 表格文本 (浏览器点击“导出 CSV”时下载)
static int build_csv(char *out, size_t out_sz) {
    pthread_mutex_lock(&state_lock);
    // 开头写入 UTF-8 BOM (\xEF\xBB\xBF)，让 Windows Excel 双击打开中文表头不会乱码
    int pos = snprintf(out, out_sz, "\xEF\xBB\xBF时间,温度(C),湿度(%%RH),光照(Lx)\r\n");
    int start = (g_state.hist_count < MAX_HISTORY) ? 0 : g_state.hist_head;
    for (int i = 0; i < g_state.hist_count && pos < (int)out_sz - 64; i++) {
        int idx = (start + i) % MAX_HISTORY;
        HistoryPoint *p = &g_state.history[idx];
        pos += snprintf(out + pos, out_sz - (size_t)pos, "%s,%d,%d,%d\r\n", p->ts, p->temp, p->humi, p->light);
    }
    pthread_mutex_unlock(&state_lock);
    return pos;
}

/* ==================== 线程1：HTTP Web 服务器 (处理浏览器页面与控制请求) ==================== */
void *thread_web_server(void *arg) {
    (void)arg;                              // 消除未使用参数警告
    int server_fd, new_socket;              // server_fd: 监听套接字; new_socket: 每次浏览器连入的通信套接字
    struct sockaddr_in address;             // IPv4 服务器地址结构
    int opt = 1;
    socklen_t addrlen = sizeof(address);

    // 1. 创建 IPv4 (AF_INET) TCP 流式套接字 (SOCK_STREAM)
    if ((server_fd = socket(AF_INET, SOCK_STREAM, 0)) < 0) pthread_exit(NULL);
    // 2. 开启端口复用 SO_REUSEADDR，防止程序重启时因端口处于 TIME_WAIT 状态导致 bind 失败
    setsockopt(server_fd, SOL_SOCKET, SO_REUSEADDR, &opt, sizeof(opt));

    // 3. 绑定本机所有网卡(INADDR_ANY)的 8080 端口 (htons 将主机字节序转为网络大端字节序)
    memset(&address, 0, sizeof(address));
    address.sin_family = AF_INET;
    address.sin_addr.s_addr = INADDR_ANY;
    address.sin_port = htons(WEB_PORT);

    if (bind(server_fd, (struct sockaddr *)&address, sizeof(address)) < 0) {
        perror("Web 端口绑定失败");
        pthread_exit(NULL);
    }
    // 4. 开始监听客户端连接，内核全连接队列长度设为 16
    if (listen(server_fd, 16) < 0) pthread_exit(NULL);

    printf("🌐 [Web] 驾驶舱服务已启动: Port %d\n", WEB_PORT);
    add_log("SYS", "HTTP 边缘监控驾驶舱已启动 (Port 8080)");

    char resp_buf[16384];                   // 16KB 响应缓冲区，用于存放 JSON 或 CSV 内容

    // 5. 循环接受浏览器请求并进行路由分发
    while (1) {
        // 阻塞等待浏览器建立 TCP 连接
        if ((new_socket = accept(server_fd, (struct sockaddr *)&address, &addrlen)) < 0) continue;

        char req[1024] = {0};
        ssize_t n = read(new_socket, req, sizeof(req) - 1); // 读取浏览器发来的 HTTP 请求报文头
        if (n <= 0) {
            close(new_socket);
            continue;
        }

        // --- 路由 1: 前端每秒轮询的完整状态 JSON 接口 ---
        if (strncmp(req, "GET /api/status", 15) == 0) {
            int len = build_status_json(resp_buf, sizeof(resp_buf));
            send_http(new_socket, "application/json; charset=utf-8", resp_buf, (size_t)len, NULL);
        }
        // --- 路由 2: 保留旧版纯文本数据接口 (向后兼容) ---
        else if (strncmp(req, "GET /data ", 10) == 0) {
            pthread_mutex_lock(&state_lock);
            int len = snprintf(resp_buf, sizeof(resp_buf), "%d,%d,%d,%d",
                g_state.temp, g_state.humi, g_state.light, g_state.enable_auto_mode);
            pthread_mutex_unlock(&state_lock);
            send_http(new_socket, "text/plain", resp_buf, (size_t)len, NULL);
        }
        // --- 路由 3: 导出 CSV 历史数据文件 ---
        else if (strncmp(req, "GET /export.csv", 15) == 0) {
            int len = build_csv(resp_buf, sizeof(resp_buf));
            send_http(new_socket, "text/csv; charset=utf-8", resp_buf, (size_t)len,
                "Content-Disposition: attachment; filename=\"iot_gateway_history.csv\"\r\n"); // 触发浏览器文件下载
        }
        // --- 路由 4: 手动强制开灯 ---
        else if (strncmp(req, "POST /led_on", 12) == 0) {
            pthread_mutex_lock(&state_lock);
            g_state.enable_auto_mode = 0;           // 切为手动模式，暂停 AI 自动介入
            g_state.led_state = 1;                  // 预期灯亮
            g_state.led_ack_confirmed = 0;          // 清除旧 ACK，等待 STM32 新的回执确认
            add_log_locked("CMD", "用户手动强制开灯 -> 下发 $CMD,LED,1#");
            pthread_mutex_unlock(&state_lock);
            serial_send_cmd("$CMD,LED,1#");         // 加锁发显式开灯命令给 STM32
            printf("🕹️ [User] 手动强制开灯 ($CMD,LED,1#)\n");
            send_http(new_socket, "text/plain", "OK", 2, NULL);
        }
        // --- 路由 5: 手动强制关灯 ---
        else if (strncmp(req, "POST /led_off", 13) == 0) {
            pthread_mutex_lock(&state_lock);
            g_state.enable_auto_mode = 0;           // 切为手动模式
            g_state.led_state = 0;                  // 预期灯灭
            g_state.led_ack_confirmed = 0;          // 等待新 ACK
            add_log_locked("CMD", "用户手动强制关灯 -> 下发 $CMD,LED,0#");
            pthread_mutex_unlock(&state_lock);
            serial_send_cmd("$CMD,LED,0#");         // 加锁发显式关灯命令给 STM32
            printf("🕹️ [User] 手动强制关灯 ($CMD,LED,0#)\n");
            send_http(new_socket, "text/plain", "OK", 2, NULL);
        }
        // --- 路由 6: 兼容旧版手动翻转接口 ---
        else if (strncmp(req, "POST /toggle", 12) == 0) {
            pthread_mutex_lock(&state_lock);
            g_state.enable_auto_mode = 0;
            g_state.led_state = !g_state.led_state;
            g_state.led_ack_confirmed = 0;
            add_log_locked("CMD", "用户手动翻转灯 -> 下发 $CMD,LED#");
            pthread_mutex_unlock(&state_lock);
            serial_send_cmd("$CMD,LED#");
            send_http(new_socket, "text/plain", "OK", 2, NULL);
        }
        // --- 路由 7: 恢复 AI 边缘自动光控 ---
        else if (strncmp(req, "POST /auto_on", 13) == 0) {
            pthread_mutex_lock(&state_lock);
            g_state.enable_auto_mode = 1;           // 重新开启自动托管
            g_state.auto_last_cmd = -1;             // 重置上次记录，下一帧传感器数据一来立即按当前阈值校准灯状态
            add_log_locked("AI", "恢复 AI 边缘自动光控托管模式");
            pthread_mutex_unlock(&state_lock);
            printf("🤖 [User] 恢复 AI 自动托管\n");
            send_http(new_socket, "text/plain", "OK", 2, NULL);
        }
        // --- 路由 8: 网页滑动条动态修改边缘滞回阈值与高温阈值 ---
        else if (strncmp(req, "POST /threshold", 15) == 0) {
            int lo = 20, hi = 35, tp = 32;
            char *q = strchr(req, '?');             // 找到 URL 查询参数起始位置 "?low=xx&high=yy&temp=zz"
            if (q) {
                sscanf(q, "?low=%d&high=%d&temp=%d", &lo, &hi, &tp); // 提取 3 个整数阈值
                // 后端合法性校验，防止非法输入破坏滞回区间
                if (lo < 1) lo = 1;
                if (lo > 90) lo = 90;
                if (hi <= lo) hi = lo + 5;          // 强制保持至少 5 Lx 的滞回死区
                if (hi > 99) hi = 99;
                if (tp < 15) tp = 15;
                if (tp > 60) tp = 60;
                char msg[96];
                snprintf(msg, sizeof(msg), "策略更新: 光照<%d开灯, >%d关灯, 高温>=%d℃告警", lo, hi, tp);
                pthread_mutex_lock(&state_lock);
                g_state.light_low_th = lo;          // 立即更新运行中阈值
                g_state.light_high_th = hi;
                g_state.temp_alarm_th = tp;
                g_state.auto_last_cmd = -1;         // 触发下帧重新按新阈值判断
                add_log_locked("SYS", msg);
                pthread_mutex_unlock(&state_lock);
                printf("⚙️ [Config] %s\n", msg);
            }
            send_http(new_socket, "text/plain", "OK", 2, NULL);
        }
        // --- 路由 9: 清空历史折线图与极值统计 ---
        else if (strncmp(req, "POST /reset_stats", 17) == 0) {
            pthread_mutex_lock(&state_lock);
            g_state.hist_head = 0;
            g_state.hist_count = 0;
            if (g_state.has_data) {                 // 将最大最小值重置为当前值
                g_state.temp_min = g_state.temp_max = g_state.temp;
                g_state.humi_min = g_state.humi_max = g_state.humi;
                g_state.light_min = g_state.light_max = g_state.light;
            }
            add_log_locked("SYS", "已重置历史趋势曲线与极值统计");
            pthread_mutex_unlock(&state_lock);
            send_http(new_socket, "text/plain", "OK", 2, NULL);
        }
        // --- 默认路由: 返回主监控驾驶舱 HTML 页面 ---
        else {
            send_http(new_socket, "text/html; charset=utf-8", DASHBOARD_HTML, sizeof(DASHBOARD_HTML) - 1, NULL);
        }

        close(new_socket);                          // 短连接处理完毕，立刻关闭释放文件描述符
    }
    return NULL;
}

/* ==================== 线程2：生产者 (专职极速搬运串口原始字节进 RingBuffer) ==================== */
void *thread_uart_reader(void *arg) {
    (void)arg;
    char temp_buf[256];                             // 每次批量从内核串口缓冲区最多读 256 字节
    printf("🧵 [Producer] 生产者线程启动: 监听串口数据流...\n");

    while (1) {
        if (serial_fd < 0) {                        // 如果串口没打开，每秒休眠一次避免空转
            sleep(1);
            continue;
        }
        // 非阻塞读取底层串口数据，不做任何耗时字符串解析，防止高频数据下内核 FIFO 溢出丢包
        ssize_t len = read(serial_fd, temp_buf, sizeof(temp_buf));
        if (len > 0) {
            for (ssize_t i = 0; i < len; i++) {
                rb_put(&rb, temp_buf[i]);           // 逐字节极速塞进线程安全的环形缓冲区
            }
        } else {
            usleep(1000);                           // 没数据时休眠 1ms，降低 CPU 占用率
        }
    }
    return NULL;
}

/* ==================== 线程3：消费者 (FSM 状态机解粘包 + 边缘计算决策 + ACK 闭环解析) ==================== */
void *thread_parser(void *arg) {
    (void)arg;
    char data_buf[64];                              // 存放一帧剥离了 '$' 和 '#' 的完整帧体
    int data_idx = 0;                               // 当前帧体写入下标
    int parser_state = 0;                           // 有限状态机(FSM)状态: 0=寻找帧头'$', 1=接收数据等待帧尾'#'

    printf("🧵 [Consumer] 消费者线程启动: 等待解析协议帧...\n");

    while (1) {
        char c = rb_get(&rb);                       // 阻塞取 1 字节 (缓冲区空时自动睡觉，0 CPU 占用)

        if (parser_state == 0) {                    // 状态 0: 过滤杂波，直到遇见帧头 '$'
            if (c == '$') {
                parser_state = 1;                   // 切到状态 1 开始收数据
                data_idx = 0;                       // 清空帧下标
            }
        } else {                                    // 状态 1: 正在接收帧体
            if (c == '#') {                         // 遇见帧尾 '#': 完整一帧接收完毕！(完美解决串口粘包/半包)
                parser_state = 0;                   // 状态机复位，准备找下一帧
                data_buf[data_idx] = '\0';          // 补字符串结束符，方便用 strncmp / sscanf 解析

                /* --- 分支 1: 解析上行传感器数据帧 "ENV,temp,humi,light" --- */
                if (strncmp(data_buf, "ENV,", 4) == 0) {
                    int t = 0, h = 0, l = 0;
                    // sscanf 返回成功提取的字段个数，必须 == 3 才认为数据帧完整合法
                    if (sscanf(data_buf + 4, "%d,%d,%d", &t, &h, &l) == 3) {
                        int need_cmd = -1;          // 临时标记本次是否需要发串口指令 (-1=不发, 1=开灯, 0=关灯)
                        int low_th = 20, high_th = 35;

                        pthread_mutex_lock(&state_lock);    // 加锁更新全局状态、极值、历史数组与边缘决策
                        g_state.temp = t;
                        g_state.humi = h;
                        g_state.light = l;
                        g_state.rx_frames++;                // 收包计数 +1
                        g_state.last_rx_time = time(NULL);  // 刷新最后在线时间戳 (喂狗)

                        // 更新运行期历史极值 (Max / Min)
                        if (!g_state.has_data) {            // 首次收到数据，极值全部初始化为当前值
                            g_state.has_data = 1;
                            g_state.temp_min = g_state.temp_max = t;
                            g_state.humi_min = g_state.humi_max = h;
                            g_state.light_min = g_state.light_max = l;
                            add_log_locked("SYS", "首次接收到 STM32 $ENV 传感器数据帧");
                        } else {                            // 后续数据逐项比较刷新最大最小值
                            if (t < g_state.temp_min) g_state.temp_min = t;
                            if (t > g_state.temp_max) g_state.temp_max = t;
                            if (h < g_state.humi_min) g_state.humi_min = h;
                            if (h > g_state.humi_max) g_state.humi_max = h;
                            if (l < g_state.light_min) g_state.light_min = l;
                            if (l > g_state.light_max) g_state.light_max = l;
                        }

                        // 追加到 60 帧环形历史数组 (供 Canvas 折线图与 CSV 导出)
                        HistoryPoint *hp = &g_state.history[g_state.hist_head];
                        get_time_str(hp->ts, sizeof(hp->ts));
                        hp->temp = t;
                        hp->humi = h;
                        hp->light = l;
                        g_state.hist_head = (g_state.hist_head + 1) % MAX_HISTORY;
                        if (g_state.hist_count < MAX_HISTORY) g_state.hist_count++;

                        // 边缘计算滞回控制逻辑 (施密特触发防抖思想: 低于 low_th 开，高于 high_th 关，中间保持不变)
                        low_th = g_state.light_low_th;
                        high_th = g_state.light_high_th;
                        if (g_state.enable_auto_mode == 1) {
                            if (l < low_th && g_state.auto_last_cmd != 1) {
                                need_cmd = 1;               // 记下解锁后去发开灯命令 (避免持 state_lock 时做串口 I/O)
                                g_state.auto_last_cmd = 1;
                                g_state.led_state = 1;
                                g_state.led_ack_confirmed = 0;
                                char msg[96];
                                snprintf(msg, sizeof(msg), "光照 %d < %d Lx -> 自动开灯 ($CMD,LED,1#)", l, low_th);
                                add_log_locked("AI", msg);
                            } else if (l > high_th && g_state.auto_last_cmd != 0) {
                                need_cmd = 0;               // 记下解锁后去发关灯命令
                                g_state.auto_last_cmd = 0;
                                g_state.led_state = 0;
                                g_state.led_ack_confirmed = 0;
                                char msg[96];
                                snprintf(msg, sizeof(msg), "光照 %d > %d Lx -> 自动关灯 ($CMD,LED,0#)", l, high_th);
                                add_log_locked("AI", msg);
                            }
                        }
                        pthread_mutex_unlock(&state_lock);  // 先释放状态锁，再进行串口 I/O，降低锁粒度防死锁

                        printf("📥 [ENV] T:%d℃ H:%d%% L:%dLx\n", t, h, l);

                        // 根据决策结果，通过显式协议下发控制命令给 STM32
                        if (need_cmd == 1) {
                            printf("🌙 [AI] 光照(%d) < %d -> 发送 $CMD,LED,1#\n", l, low_th);
                            serial_send_cmd("$CMD,LED,1#");
                        } else if (need_cmd == 0) {
                            printf("☀️ [AI] 光照(%d) > %d -> 发送 $CMD,LED,0#\n", l, high_th);
                            serial_send_cmd("$CMD,LED,0#");
                        }
                    }
                }
                /* --- 分支 2: 解析 STM32 硬件执行回执帧 "ACK,LED,0" 或 "ACK,LED,1" --- */
                else if (strncmp(data_buf, "ACK,LED,", 8) == 0) {
                    int st = (data_buf[8] == '1') ? 1 : 0;  // 提取 STM32 真实硬件引脚电平状态
                    pthread_mutex_lock(&state_lock);
                    g_state.led_state = st;                 // 以硬件真实状态为准同步前端灯泡
                    g_state.led_ack_confirmed = 1;          // 置位闭环确认徽章
                    g_state.ack_frames++;                   // ACK 计数 +1
                    g_state.last_rx_time = time(NULL);      // 刷新在线心跳
                    add_log_locked("ACK", st ? "STM32 回执确认: PB12 灯已点亮 (ON)" : "STM32 回执确认: PB12 灯已熄灭 (OFF)");
                    pthread_mutex_unlock(&state_lock);
                    printf("✅ [ACK] STM32 硬件确认 LED=%d\n", st);
                }
            } else if (c == '$') {
                data_idx = 0;                               // 帧体中途又遇到 '$' (说明上一帧损坏丢尾)，重新从头接收
            } else if (data_idx < (int)sizeof(data_buf) - 1) {
                data_buf[data_idx++] = c;                   // 存入有效字符，同时防数组越界溢出
            }
        }
    }
    return NULL;
}

/* ==================== 主入口: 初始化资源并拉起 3 个工作线程 ==================== */
int main(void) {
    // 忽略 SIGPIPE 信号: 防止浏览器中途突然关闭连接时，服务端 write() 触发内核默认杀进程
    signal(SIGPIPE, SIG_IGN);

    // 1. 初始化线程安全环形缓冲区
    rb_init(&rb);

    // 2. 初始化全局状态与默认边缘策略参数
    memset(&g_state, 0, sizeof(g_state));
    g_state.enable_auto_mode = 1;           // 默认开启 AI 自动光控
    g_state.auto_last_cmd = -1;             // 尚未发出过自动指令
    g_state.light_low_th = 20;              // 默认光照 < 20 开灯
    g_state.light_high_th = 35;             // 默认光照 > 35 关灯
    g_state.temp_alarm_th = 32;             // 默认温度 >= 32℃ 告警
    g_state.start_time = time(NULL);        // 记录程序启动时刻

    // 3. 打开并配置 Linux 串口设备
    serial_fd = open_serial(SERIAL_PORT);
    if (serial_fd < 0) {
        printf("⚠️ 警告: 串口打开失败 (%s)\n", SERIAL_PORT);
        add_log("WARN", "串口打开失败, 请检查设备名与权限");
    } else {
        printf("✅ [Serial] 串口连接成功: %s\n", SERIAL_PORT);
        add_log("SYS", "串口初始化成功 (115200 8N1 Raw Mode)");
    }

    // 4. 创建并并行启动 3 个 POSIX 线程: Web 服务线程 + 串口生产者线程 + 协议解析消费者线程
    pthread_t t_web, t_reader, t_parser;
    pthread_create(&t_web, NULL, thread_web_server, NULL);
    pthread_create(&t_reader, NULL, thread_uart_reader, NULL);
    pthread_create(&t_parser, NULL, thread_parser, NULL);

    // 5. 主线程阻塞等待子线程结束 (正常情况下子线程都是死循环，因此主进程持续常驻运行)
    pthread_join(t_web, NULL);
    pthread_join(t_reader, NULL);
    pthread_join(t_parser, NULL);

    // 6. 退出清理: 关闭串口文件描述符
    if (serial_fd >= 0) close(serial_fd);
    return 0;
}
