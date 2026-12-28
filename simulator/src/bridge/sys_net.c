#include "bridge.h"
#include "wasm_container.h"

#include <curl/curl.h>
#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define MAX_NET_SLOTS    8
#define MAX_NET_RESP_LEN (32 * 1024)

typedef struct {
    bool     used;
    uint32_t session_id;
    char    *resp_buf;
    size_t   resp_len;
} net_slot_t;

typedef struct {
    int32_t  req_id;
    int32_t  cb_id;
    uint32_t session_id;
    bool     is_post;
    char     url[512];
    char     content_type[128];
    char    *post_body;
} net_job_t;

typedef struct {
    int32_t  cb_id;
    int32_t  req_id;
    int32_t  status;
    int32_t  body_len;
    uint32_t session_id;
    char    *resp_buf;
} net_done_ev_t;

static pthread_mutex_t g_net_lock = PTHREAD_MUTEX_INITIALIZER;
static net_slot_t      g_slots[MAX_NET_SLOTS];
static bool            g_curl_inited = false;

void sys_net_init(void) {
    if (!g_curl_inited) {
        curl_global_init(CURL_GLOBAL_DEFAULT);
        g_curl_inited = true;
    }
    pthread_mutex_lock(&g_net_lock);
    memset(g_slots, 0, sizeof(g_slots));
    pthread_mutex_unlock(&g_net_lock);
}

void sys_net_cleanup(void) {
    pthread_mutex_lock(&g_net_lock);
    for (int i = 1; i < MAX_NET_SLOTS; i++) {
        free(g_slots[i].resp_buf);
        memset(&g_slots[i], 0, sizeof(g_slots[i]));
    }
    pthread_mutex_unlock(&g_net_lock);
}

typedef struct {
    char  *data;
    size_t len;
    size_t cap;
} curl_buf_t;

static size_t curl_write_cb(void *ptr, size_t size, size_t nmemb, void *userdata) {
    curl_buf_t *b = (curl_buf_t *)userdata;
    size_t n = size * nmemb;
    if (b->len >= MAX_NET_RESP_LEN) return n; /* discard overflow cleanly */
    size_t copy_n = n;
    if (b->len + copy_n > MAX_NET_RESP_LEN) {
        copy_n = MAX_NET_RESP_LEN - b->len;
    }
    if (b->len + copy_n + 1 > b->cap) {
        size_t new_cap = b->cap ? b->cap * 2 : 1024;
        while (new_cap < b->len + copy_n + 1) new_cap *= 2;
        if (new_cap > MAX_NET_RESP_LEN + 1) new_cap = MAX_NET_RESP_LEN + 1;
        char *nb = (char *)realloc(b->data, new_cap);
        if (!nb) return 0;
        b->data = nb;
        b->cap = new_cap;
    }
    memcpy(b->data + b->len, ptr, copy_n);
    b->len += copy_n;
    b->data[b->len] = '\0';
    return n;
}

static void on_net_done_main(void *user_data) {
    net_done_ev_t *ev = (net_done_ev_t *)user_data;

    pthread_mutex_lock(&g_net_lock);
    if (ev->req_id > 0 && ev->req_id < MAX_NET_SLOTS &&
        g_slots[ev->req_id].used && g_slots[ev->req_id].session_id == ev->session_id) {
        free(g_slots[ev->req_id].resp_buf);
        g_slots[ev->req_id].resp_buf = ev->resp_buf;
        g_slots[ev->req_id].resp_len = (ev->body_len > 0) ? (size_t)ev->body_len : 0;
        ev->resp_buf = NULL;
    } else {
        free(ev->resp_buf);
        ev->resp_buf = NULL;
    }
    pthread_mutex_unlock(&g_net_lock);

    int32_t cb_id = ev->cb_id;
    int32_t req_id = ev->req_id;
    int32_t status = ev->status;
    int32_t body_len = ev->body_len;
    free(ev);

    wasm_container_dispatch_net_event(cb_id, req_id, status, body_len);
}

static void *net_worker_thread(void *arg) {
    net_job_t *job = (net_job_t *)arg;
    curl_buf_t buf = {0};
    long http_code = -1;

    CURL *curl = curl_easy_init();
    if (curl) {
        struct curl_slist *headers = NULL;
        curl_easy_setopt(curl, CURLOPT_URL, job->url);
        curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
        curl_easy_setopt(curl, CURLOPT_WRITEDATA, &buf);
        curl_easy_setopt(curl, CURLOPT_FOLLOWLOCATION, 1L);
        curl_easy_setopt(curl, CURLOPT_TIMEOUT, 10L);
        curl_easy_setopt(curl, CURLOPT_CONNECTTIMEOUT, 5L);
        curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

        if (job->is_post) {
            curl_easy_setopt(curl, CURLOPT_POST, 1L);
            curl_easy_setopt(curl, CURLOPT_POSTFIELDS, job->post_body ? job->post_body : "");
            if (job->content_type[0]) {
                char hdr[192];
                snprintf(hdr, sizeof(hdr), "Content-Type: %s", job->content_type);
                headers = curl_slist_append(headers, hdr);
                curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
            }
        }

        CURLcode res = curl_easy_perform(curl);
        if (res == CURLE_OK) {
            curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);
        } else {
            http_code = -(long)res;
        }
        if (headers) curl_slist_free_all(headers);
        curl_easy_cleanup(curl);
    }

    net_done_ev_t *ev = (net_done_ev_t *)calloc(1, sizeof(net_done_ev_t));
    if (ev) {
        ev->cb_id = job->cb_id;
        ev->req_id = job->req_id;
        ev->status = (int32_t)http_code;
        ev->body_len = (int32_t)buf.len;
        ev->session_id = job->session_id;
        ev->resp_buf = buf.data;
        bridge_post_event(on_net_done_main, ev, job->session_id);
    } else {
        free(buf.data);
    }

    free(job->post_body);
    free(job);
    return NULL;
}

static int32_t start_http_request(const char *url, bool is_post,
                                  const char *content_type, const char *body,
                                  int32_t cb_id) {
    if (!wasm_container_has_permission(TAPP_PERM_NET)) {
        fprintf(stderr, "[sys_net] Permission denied (add \"net\" to manifest.json permissions)\n");
        return -1;
    }
    if (!url || !url[0]) return -1;

    uint32_t sid = wasm_container_get_session_id();
    int32_t req_id = -1;

    pthread_mutex_lock(&g_net_lock);
    for (int i = 1; i < MAX_NET_SLOTS; i++) {
        if (!g_slots[i].used) {
            g_slots[i].used = true;
            g_slots[i].session_id = sid;
            g_slots[i].resp_buf = NULL;
            g_slots[i].resp_len = 0;
            req_id = i;
            break;
        }
    }
    pthread_mutex_unlock(&g_net_lock);

    if (req_id < 0) return -1;

    net_job_t *job = (net_job_t *)calloc(1, sizeof(net_job_t));
    if (!job) return -1;
    job->req_id = req_id;
    job->cb_id = cb_id;
    job->session_id = sid;
    job->is_post = is_post;
    snprintf(job->url, sizeof(job->url), "%s", url);
    if (content_type) snprintf(job->content_type, sizeof(job->content_type), "%s", content_type);
    if (is_post && body) job->post_body = strdup(body);

    pthread_t th;
    if (pthread_create(&th, NULL, net_worker_thread, job) != 0) {
        free(job->post_body);
        free(job);
        pthread_mutex_lock(&g_net_lock);
        g_slots[req_id].used = false;
        pthread_mutex_unlock(&g_net_lock);
        return -1;
    }
    pthread_detach(th);
    return req_id;
}

static int32_t native_http_get(wasm_exec_env_t env, const char *url, int32_t cb_id) {
    (void)env;
    return start_http_request(url, false, NULL, NULL, cb_id);
}

static int32_t native_http_post(wasm_exec_env_t env, const char *url,
                                const char *content_type, const char *body, int32_t cb_id) {
    (void)env;
    return start_http_request(url, true, content_type, body, cb_id);
}

static int32_t native_http_read(wasm_exec_env_t env, int32_t req_id,
                                void *out_buf, uint32_t buf_len) {
    (void)env;
    if (req_id <= 0 || req_id >= MAX_NET_SLOTS || !out_buf || buf_len == 0) return -1;

    int32_t copied = -1;
    pthread_mutex_lock(&g_net_lock);
    if (g_slots[req_id].used) {
        if (g_slots[req_id].resp_buf && g_slots[req_id].resp_len > 0) {
            size_t n = g_slots[req_id].resp_len;
            if (n >= buf_len) n = buf_len - 1;
            memcpy(out_buf, g_slots[req_id].resp_buf, n);
            ((char *)out_buf)[n] = '\0';
            copied = (int32_t)n;
        } else {
            ((char *)out_buf)[0] = '\0';
            copied = 0;
        }
        /* Free slot after read */
        free(g_slots[req_id].resp_buf);
        memset(&g_slots[req_id], 0, sizeof(g_slots[req_id]));
    }
    pthread_mutex_unlock(&g_net_lock);
    return copied;
}

static NativeSymbol g_sys_net_natives[] = {
    { "http_get",  (void *)native_http_get,  "($i)i",   NULL },
    { "http_post", (void *)native_http_post, "($$$i)i", NULL },
    { "http_read", (void *)native_http_read, "(i*~)i",  NULL },
};

NativeSymbol *sys_net_get_natives(uint32_t *count) {
    *count = (uint32_t)(sizeof(g_sys_net_natives) / sizeof(g_sys_net_natives[0]));
    return g_sys_net_natives;
}
