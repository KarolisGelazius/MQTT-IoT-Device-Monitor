#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <stdbool.h>
#include <signal.h>
#include <unistd.h>
#include <time.h>

#include <mosquitto.h>
#include <cjson/cJSON.h>

#define MAX_DEVICES 64

typedef struct {
    char device_id[64];
    double temperature;
    double humidity;
    int battery;
    time_t timestamp;
    bool active;
} DeviceState;

typedef struct {
    char *host;
    int port;
    char *log_file_path;
    FILE *log_file;
    DeviceState devices[MAX_DEVICES];
    int device_count;
} AppContext;

static volatile sig_atomic_t keep_running = 1;

static void handle_sigint(int sig) {
    (void)sig;
    keep_running = 0;
}

static void onConnect(struct mosquitto *mosq, void *userdata, int rc) {
    (void)userdata;
    if (rc == 0) {
        printf("[MQTT] Connected to broker. Subscribing to iot/devices/+/telemetry...\n");
        int sub_rc = mosquitto_subscribe(mosq, NULL, "iot/devices/+/telemetry", 1);
        if (sub_rc != MOSQ_ERR_SUCCESS) {
            fprintf(stderr, "[MQTT] Subscribe failed: %s\n", mosquitto_strerror(sub_rc));
        }
    } else {
        fprintf(stderr, "[MQTT] Connection refused (code %d): %s\n", rc, mosquitto_connack_string(rc));
    }
}

static void onDisconnect(struct mosquitto *mosq, void *userdata, int rc) {
    (void)mosq;
    (void)userdata;
    if (rc != 0) {
        fprintf(stderr, "[MQTT] Unexpected disconnect (code %d). Reconnecting...\n", rc);
    } else {
        printf("[MQTT] Disconnected cleanly.\n");
    }
}

static DeviceState *get_or_create_device(AppContext *ctx, const char *device_id) {
    for (int i = 0; i < ctx->device_count; i++) {
        if (strcmp(ctx->devices[i].device_id, device_id) == 0) {
            return &ctx->devices[i];
        }
    }

    if (ctx->device_count >= MAX_DEVICES) {
        return NULL;
    }

    DeviceState *dev = &ctx->devices[ctx->device_count++];
    memset(dev, 0, sizeof(*dev));
    snprintf(dev->device_id, sizeof(dev->device_id), "%s", device_id);
    dev->active = true;
    return dev;
}

static void onMessage(struct mosquitto *mosq, void *userdata, const struct mosquitto_message *msg) {
    (void)mosq;
    AppContext *ctx = (AppContext *)userdata;

    if (msg->payloadlen <= 0 || msg->payload == NULL) {
        return;
    }

    cJSON *root = cJSON_ParseWithLength((const char *)msg->payload, (size_t)msg->payloadlen);
    if (root == NULL) {
        fprintf(stderr, "[WARN] Invalid JSON on topic '%s'\n", msg->topic);
        return;
    }

    char device_id[64] = "unknown";
    const cJSON *id_item = cJSON_GetObjectItemCaseSensitive(root, "device_id");
    if (cJSON_IsString(id_item) && id_item->valuestring != NULL) {
        snprintf(device_id, sizeof(device_id), "%s", id_item->valuestring);
    } else {
        sscanf(msg->topic, "iot/devices/%63[^/]/telemetry", device_id);
    }

    const cJSON *temp_item = cJSON_GetObjectItemCaseSensitive(root, "temperature");
    const cJSON *hum_item  = cJSON_GetObjectItemCaseSensitive(root, "humidity");
    const cJSON *bat_item  = cJSON_GetObjectItemCaseSensitive(root, "battery");

    if (!cJSON_IsNumber(temp_item) || !cJSON_IsNumber(hum_item) || !cJSON_IsNumber(bat_item)) {
        fprintf(stderr, "[WARN] Missing or non-numeric telemetry fields for '%s'\n", device_id);
        cJSON_Delete(root);
        return;
    }

    DeviceState *dev = get_or_create_device(ctx, device_id);
    if (dev != NULL) {
        dev->temperature = temp_item->valuedouble;
        dev->humidity    = hum_item->valuedouble;
        dev->battery     = bat_item->valueint;
        dev->timestamp   = time(NULL);
    }

    char time_buf[32];
    time_t now = time(NULL);
    struct tm tm_info;
    localtime_r(&now, &tm_info);
    strftime(time_buf, sizeof(time_buf), "%Y-%m-%d %H:%M:%S", &tm_info);

    const char *alert = "";
    if (temp_item->valuedouble > 35.0) {
        alert = " [ALERT: HIGH TEMP]";
    } else if (bat_item->valueint < 20) {
        alert = " [ALERT: LOW BATTERY]";
    } else if (hum_item->valuedouble > 80.0) {
        alert = " [ALERT: HIGH HUMIDITY]";
    }

    printf("[%s] Device: %-12s | Temp: %6.2f C | Humidity: %5.1f %% | Battery: %3d%%%s\n",
           time_buf, device_id, temp_item->valuedouble, hum_item->valuedouble, bat_item->valueint, alert);

    if (ctx->log_file != NULL) {
        fprintf(ctx->log_file, "[%s] Device: %s | Temp: %.2f C | Humidity: %.1f %% | Battery: %d%%%s\n",
                time_buf, device_id, temp_item->valuedouble, hum_item->valuedouble, bat_item->valueint, alert);
        fflush(ctx->log_file);
    }

    cJSON_Delete(root);
}

static void print_summary(const AppContext *ctx) {
    printf("\n--- Session Summary (%d device(s) seen) ---\n", ctx->device_count);
    for (int i = 0; i < ctx->device_count; i++) {
        const DeviceState *d = &ctx->devices[i];
        char last_seen[32];
        struct tm tm_info;
        localtime_r(&d->timestamp, &tm_info);
        strftime(last_seen, sizeof(last_seen), "%Y-%m-%d %H:%M:%S", &tm_info);

        printf("  %-14s | Temp: %6.2f C | Humidity: %5.1f %% | Battery: %3d%% | Last seen: %s\n",
               d->device_id, d->temperature, d->humidity, d->battery, last_seen);
    }
}

int main(int argc, char *argv[]) {
    AppContext ctx = {
        .host = "localhost",
        .port = 1883,
        .log_file_path = NULL,
        .log_file = NULL,
        .device_count = 0
    };

    int opt;
    while ((opt = getopt(argc, argv, "H:P:o:h")) != -1) {
        if (opt == 'H') {
            ctx.host = optarg;
        } else if (opt == 'P') {
            char *endptr = NULL;
            long port = strtol(optarg, &endptr, 10);
            if (*optarg == '\0' || *endptr != '\0' || port < 1 || port > 65535) {
                fprintf(stderr, "Error: Invalid port '%s'. Must be 1-65535.\n", optarg);
                return 1;
            }
            ctx.port = (int)port;
        } else if (opt == 'o') {
            ctx.log_file_path = optarg;
        } else if (opt == 'h') {
            printf("Usage: %s [-H host] [-P port] [-o log_file] [-h]\n", argv[0]);
            printf("  -H HOST   MQTT broker host (default: localhost)\n");
            printf("  -P PORT   MQTT broker port (default: 1883)\n");
            printf("  -o FILE   Optional output log file\n");
            printf("  -h        Show this help message and exit\n");
            return 0;
        } else {
            return 1;
        }
    }

    if (ctx.log_file_path != NULL) {
        ctx.log_file = fopen(ctx.log_file_path, "a");
        if (!ctx.log_file) {
            perror("fopen");
            return 1;
        }
    }

    struct sigaction sa;
    memset(&sa, 0, sizeof(sa));
    sa.sa_handler = handle_sigint;
    sigaction(SIGINT, &sa, NULL);

    mosquitto_lib_init();

    struct mosquitto *mosq = mosquitto_new("iot_c_monitor", true, &ctx);
    if (!mosq) {
        fprintf(stderr, "Error: Failed to allocate mosquitto client.\n");
        if (ctx.log_file) fclose(ctx.log_file);
        mosquitto_lib_cleanup();
        return 1;
    }

    mosquitto_connect_callback_set(mosq, onConnect);
    mosquitto_disconnect_callback_set(mosq, onDisconnect);
    mosquitto_message_callback_set(mosq, onMessage);

    int rc = mosquitto_connect_async(mosq, ctx.host, ctx.port, 60);
    if (rc != MOSQ_ERR_SUCCESS) {
        fprintf(stderr, "Error: mosquitto_connect_async failed: %s\n", mosquitto_strerror(rc));
        mosquitto_destroy(mosq);
        if (ctx.log_file) fclose(ctx.log_file);
        mosquitto_lib_cleanup();
        return 1;
    }

    rc = mosquitto_loop_start(mosq);
    if (rc != MOSQ_ERR_SUCCESS) {
        fprintf(stderr, "Error: mosquitto_loop_start failed: %s\n", mosquitto_strerror(rc));
        mosquitto_destroy(mosq);
        if (ctx.log_file) fclose(ctx.log_file);
        mosquitto_lib_cleanup();
        return 1;
    }

    printf("Monitoring %s:%d (Ctrl+C to stop)...\n", ctx.host, ctx.port);
    while (keep_running) {
        sleep(1);
    }

    mosquitto_disconnect(mosq);
    mosquitto_loop_stop(mosq, false);
    print_summary(&ctx);
    mosquitto_destroy(mosq);
    mosquitto_lib_cleanup();

    if (ctx.log_file != NULL) {
        fclose(ctx.log_file);
    }

    printf("\nShutting down\n");
    return 0;
}