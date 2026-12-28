#include "tapp_sdk.h"

#define CB_BTN_HTTP   1
#define CB_BTN_TCP    2
#define CB_BTN_MQTT   3
#define CB_BTN_EXIT   4
#define CB_HTTP_GET   10
#define CB_TCP_SOCK   20
#define CB_HTTPD_REQ  30
#define CB_MQTT_CLI   40

static int32_t g_log_lbl = -1;
static int32_t g_srv_lbl = -1;
static int32_t g_dot_id  = -1;
static int32_t g_hits    = 0;
static int32_t g_color_i = 0;
static int32_t g_mqtt_id = -1;

static int32_t str_len(const char *s) { int32_t n = 0; while (s[n]) n++; return n; }

static int32_t str_eq(const char *a, const char *b) {
    while (*a && *b) { if (*a != *b) return 0; a++; b++; }
    return (*a == *b);
}

static void int_to_str(int32_t v, char *buf) {
    char tmp[16]; int n = 0;
    if (v == 0) { buf[0] = '0'; buf[1] = '\0'; return; }
    if (v < 0) { *buf++ = '-'; v = -v; }
    while (v > 0) { tmp[n++] = (char)('0' + (v % 10)); v /= 10; }
    for (int i = n - 1; i >= 0; i--) *buf++ = tmp[i];
    *buf = '\0';
}

static void append_str(char *dst, int *pos, const char *src) {
    while (*src) dst[(*pos)++] = *src++;
    dst[*pos] = '\0';
}

static void set_log(const char *msg, int32_t color) {
    if (g_log_lbl > 0) {
        sys_ui_set_text(g_log_lbl, msg);
        sys_ui_set_color(g_log_lbl, color);
    }
}

static void cycle_dot_color(void) {
    static const int32_t cols[4] = { 0x38BDF8, 0x34D399, 0xFACC15, 0xF472B6 };
    g_color_i = (g_color_i + 1) & 3;
    if (g_dot_id > 0) sys_ui_set_color(g_dot_id, cols[g_color_i]);
}

TAPP_EXPORT void app_on_launch(void) {}
TAPP_EXPORT void app_on_destroy(void) {}

TAPP_EXPORT void page_on_load(int32_t page_id, int32_t param) {
    (void)page_id; (void)param;

    int32_t title = sys_ui_create_label(0, 0, "网络工具箱");
    sys_ui_set_align(title, TAPP_ALIGN_TOP_MID, 0, 48);
    sys_ui_set_color(title, 0x38BDF8);

    g_dot_id = sys_ui_create_rect(0, 0, 14, 14, 0x34D399);
    sys_ui_set_align(g_dot_id, TAPP_ALIGN_TOP_MID, 0, 76);
    sys_ui_set_radius(g_dot_id, TAPP_RADIUS_CIRCLE);

    int32_t ok = sys_httpd_start(8088, CB_HTTPD_REQ);
    g_srv_lbl = sys_ui_create_label(0, 0,
        ok == 0 ? "本地服务运行中 (:8088)" : "端口 8088 已被占用");
    sys_ui_set_align(g_srv_lbl, TAPP_ALIGN_TOP_MID, 0, 98);
    sys_ui_set_color(g_srv_lbl, ok == 0 ? 0x34D399 : 0xF87171);

    /* Status glass output card */
    int32_t box = sys_ui_create_rect(0, 0, 322, 86, 0x0F172A);
    sys_ui_set_align(box, TAPP_ALIGN_TOP_MID, 0, 128);
    sys_ui_set_radius(box, 18);
    sys_ui_set_border(box, 1, 0x1E2E4A, 255);

    g_log_lbl = sys_ui_create_label(86, 140, "就绪，点击下方按钮测试网络接口");
    sys_ui_set_text_width(g_log_lbl, 294, 0);
    sys_ui_set_color(g_log_lbl, 0xE2E8F0);

    /* 2x2 circular-safe capsule buttons */
    int32_t b_http = sys_ui_create_button(0, 0, 134, 42, "HTTP 请求");
    sys_ui_set_align(b_http, TAPP_ALIGN_TOP_MID, -72, 232);
    sys_ui_set_radius(b_http, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(b_http, 0x2563EB);
    sys_ui_on_click(b_http, CB_BTN_HTTP);

    int32_t b_tcp = sys_ui_create_button(0, 0, 134, 42, "TCP 连通");
    sys_ui_set_align(b_tcp, TAPP_ALIGN_TOP_MID, 72, 232);
    sys_ui_set_radius(b_tcp, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(b_tcp, 0x7C3AED);
    sys_ui_on_click(b_tcp, CB_BTN_TCP);

    int32_t b_mqtt = sys_ui_create_button(0, 0, 134, 42, "MQTT 连接");
    sys_ui_set_align(b_mqtt, TAPP_ALIGN_TOP_MID, -72, 286);
    sys_ui_set_radius(b_mqtt, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(b_mqtt, 0x059669);
    sys_ui_on_click(b_mqtt, CB_BTN_MQTT);

    int32_t b_exit = sys_ui_create_button(0, 0, 134, 42, "退出");
    sys_ui_set_align(b_exit, TAPP_ALIGN_TOP_MID, 72, 286);
    sys_ui_set_radius(b_exit, TAPP_RADIUS_CIRCLE);
    sys_ui_set_color(b_exit, 0x334155);
    sys_ui_on_click(b_exit, CB_BTN_EXIT);

    int32_t tip = sys_ui_create_label(0, 0, "支持 HTTP · TCP · 网页服务 · MQTT");
    sys_ui_set_align(tip, TAPP_ALIGN_BOTTOM_MID, 0, -56);
    sys_ui_set_color(tip, 0x64748B);
}

TAPP_EXPORT void on_ui_event(int32_t cb_id, int32_t event_type) {
    (void)event_type;
    if (cb_id == CB_BTN_HTTP) {
        set_log("正在请求 127.0.0.1:8088/ping...", 0xFACC15);
        sys_net_http_get("http://127.0.0.1:8088/ping", CB_HTTP_GET);
    } else if (cb_id == CB_BTN_TCP) {
        set_log("正在建立 TCP 连接 (:8088)...", 0xFACC15);
        sys_tcp_connect("127.0.0.1", 8088, CB_TCP_SOCK);
    } else if (cb_id == CB_BTN_MQTT) {
        if (g_mqtt_id > 0) sys_mqtt_close(g_mqtt_id);
        set_log("正在连接 MQTT (:1883)...", 0xFACC15);
        g_mqtt_id = sys_mqtt_connect("127.0.0.1", 1883, "tapp-watch", CB_MQTT_CLI);
    } else if (cb_id == CB_BTN_EXIT) {
        sys_sys_exit();
    }
}

TAPP_EXPORT void on_net_event(int32_t cb_id, int32_t req_id, int32_t status, int32_t body_len) {
    (void)cb_id; (void)body_len;
    char body[128];
    int32_t n = sys_net_http_read(req_id, body, sizeof(body));
    if (n < 0) body[0] = '\0';

    char msg[192], num[16];
    int p = 0;
    append_str(msg, &p, "HTTP 响应 ");
    int_to_str(status, num);
    append_str(msg, &p, num);
    append_str(msg, &p, "：\n");
    append_str(msg, &p, body);
    set_log(msg, status == 200 ? 0x34D399 : 0xF87171);
}

TAPP_EXPORT void on_tcp_event(int32_t cb_id, int32_t sock_id, int32_t event_type, int32_t arg) {
    (void)cb_id; (void)arg;
    if (event_type == TAPP_TCP_CONNECTED) {
        const char *req = "GET /ping HTTP/1.1\r\nHost: localhost\r\nConnection: close\r\n\r\n";
        sys_tcp_send(sock_id, req, str_len(req));
    } else if (event_type == TAPP_TCP_DATA) {
        char buf[128];
        int32_t n = sys_tcp_recv(sock_id, buf, sizeof(buf) - 1);
        if (n > 0) {
            buf[n] = '\0';
            char msg[128], num[16];
            int p = 0;
            append_str(msg, &p, "TCP 收包成功（");
            int_to_str(n, num);
            append_str(msg, &p, num);
            append_str(msg, &p, " 字节）");
            set_log(msg, 0xA855F7);
        }
        sys_tcp_close(sock_id);
    } else if (event_type == TAPP_TCP_ERROR) {
        set_log("TCP 连接失败", 0xF87171);
    }
}

TAPP_EXPORT void on_http_req(int32_t cb_id, int32_t req_id, int32_t method, int32_t body_len) {
    (void)cb_id; (void)method; (void)body_len;
    char path[128];
    sys_httpd_read_path(req_id, path, sizeof(path));
    g_hits++;

    if (str_eq(path, "/ping")) {
        const char *resp = "{\"ok\":true,\"from\":\"wasm-httpd\"}";
        sys_httpd_respond(req_id, 200, "application/json", resp, str_len(resp));
    } else if (str_eq(path, "/color")) {
        cycle_dot_color();
        set_log("网页端已切换指示灯颜色！", 0x38BDF8);
        const char *resp = "{\"color\":\"toggled\"}";
        sys_httpd_respond(req_id, 200, "application/json", resp, str_len(resp));
    } else {
        const char *html =
            "<!doctype html><html><meta charset='utf-8'><body style='font-family:sans-serif;background:#0f172a;color:#fff;text-align:center;padding:40px'>"
            "<h2>灵犀表盒 WAMR 小程序</h2>"
            "<p>由手表端 WebAssembly 直接提供网页服务</p>"
            "<button onclick=\"fetch('/color')\" style='font-size:20px;padding:12px 24px'>切换表盘指示灯颜色</button>"
            "</body></html>";
        sys_httpd_respond(req_id, 200, "text/html; charset=utf-8", html, str_len(html));
    }
}

TAPP_EXPORT void on_mqtt_event(int32_t cb_id, int32_t mid, int32_t event_type, int32_t payload_len) {
    (void)cb_id; (void)payload_len;
    if (event_type == TAPP_MQTT_CONNECTED) {
        set_log("MQTT 已连接，正在订阅并发布...", 0x34D399);
        sys_mqtt_subscribe(mid, "tapp/demo", 0);
        const char *hello = "hello-from-wasm";
        sys_mqtt_publish(mid, "tapp/demo", hello, str_len(hello), 0);
    } else if (event_type == TAPP_MQTT_MESSAGE) {
        char topic[64], payload[96];
        sys_mqtt_read_topic(mid, topic, sizeof(topic));
        sys_mqtt_read_payload(mid, payload, sizeof(payload));
        char msg[192];
        int p = 0;
        append_str(msg, &p, "收到消息 [");
        append_str(msg, &p, topic);
        append_str(msg, &p, "]：\n");
        append_str(msg, &p, payload);
        set_log(msg, 0x34D399);
    } else if (event_type == TAPP_MQTT_ERROR) {
        set_log("MQTT 连接失败（未检测到 :1883 服务）", 0xF87171);
    } else if (event_type == TAPP_MQTT_DISCONNECTED) {
        set_log("MQTT 连接已断开", 0x94A3B8);
    }
}
