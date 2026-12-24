#include "spiral_widgets.h"

#include <arpa/inet.h>
#include <dirent.h>
#include <ifaddrs.h>
#include <net/if.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <time.h>
#include <unistd.h>

static void safe_copy(char *dst, size_t cap, const char *src) {
    if (!dst || cap == 0) return;
    snprintf(dst, cap, "%s", src ? src : "");
}

static void trim_nl(char *s) {
    size_t len = strlen(s);
    while (len > 0 && (s[len - 1] == '\n' || s[len - 1] == '\r' || s[len - 1] == ' ' || s[len - 1] == '\t')) {
        s[--len] = '\0';
    }
}

static void read_first_line(const char *path, char *out, size_t cap) {
    out[0] = '\0';
    FILE *fp = fopen(path, "r");
    if (!fp) return;
    if (fgets(out, (int)cap, fp)) {
        trim_nl(out);
    }
    fclose(fp);
}

static void collect_cpu_mem_load(struct spiral_sys_metrics *sys) {
    /* CPU from /proc/stat */
    FILE *fp = fopen("/proc/stat", "r");
    if (fp) {
        char line[256];
        if (fgets(line, sizeof(line), fp)) {
            unsigned long long user = 0, nice = 0, system = 0, idle = 0, iowait = 0, irq = 0, softirq = 0, steal = 0;
            if (sscanf(line, "cpu %llu %llu %llu %llu %llu %llu %llu %llu",
                       &user, &nice, &system, &idle, &iowait, &irq, &softirq, &steal) >= 4) {
                uint64_t idle_all = idle + iowait;
                uint64_t total = user + nice + system + idle + iowait + irq + softirq + steal;
                if (sys->cpu_primed && total > sys->prev_cpu_total) {
                    uint64_t dt = total - sys->prev_cpu_total;
                    uint64_t di = idle_all - sys->prev_cpu_idle;
                    sys->cpu_pct = 100.0 * (double)(dt - di) / (double)dt;
                    if (sys->cpu_pct < 0.0) sys->cpu_pct = 0.0;
                    if (sys->cpu_pct > 100.0) sys->cpu_pct = 100.0;
                }
                sys->prev_cpu_total = total;
                sys->prev_cpu_idle = idle_all;
                sys->cpu_primed = true;
            }
        }
        fclose(fp);
    }

    /* Memory from /proc/meminfo */
    fp = fopen("/proc/meminfo", "r");
    if (fp) {
        char line[256];
        long mem_total = 0, mem_avail = 0;
        while (fgets(line, sizeof(line), fp)) {
            if (sscanf(line, "MemTotal: %ld kB", &mem_total) == 1) continue;
            if (sscanf(line, "MemAvailable: %ld kB", &mem_avail) == 1) continue;
        }
        fclose(fp);
        if (mem_total > 0) {
            long used = mem_total - mem_avail;
            sys->mem_total_mb = (int)(mem_total / 1024);
            sys->mem_used_mb = (int)(used / 1024);
            sys->mem_pct = 100.0 * (double)used / (double)mem_total;
        }
    }

    /* Load average */
    fp = fopen("/proc/loadavg", "r");
    if (fp) {
        double l1 = 0.0;
        if (fscanf(fp, "%lf", &l1) == 1) sys->load1 = l1;
        fclose(fp);
    }
}

static void collect_battery(struct spiral_sys_metrics *sys) {
    sys->battery_pct = -1;
    sys->battery_charging = false;

    DIR *dir = opendir("/sys/class/power_supply");
    if (!dir) return;
    struct dirent *ent;
    while ((ent = readdir(dir)) != NULL) {
        if (strncmp(ent->d_name, "BAT", 3) == 0) {
            char p[320], buf[64];
            snprintf(p, sizeof(p), "/sys/class/power_supply/%s/capacity", ent->d_name);
            read_first_line(p, buf, sizeof(buf));
            if (buf[0]) sys->battery_pct = atoi(buf);

            snprintf(p, sizeof(p), "/sys/class/power_supply/%s/status", ent->d_name);
            read_first_line(p, buf, sizeof(buf));
            if (strcasecmp(buf, "Charging") == 0 || strcasecmp(buf, "Full") == 0) {
                sys->battery_charging = true;
            }
            break;
        }
    }
    closedir(dir);
}

static void collect_network(struct spiral_sys_metrics *sys) {
    sys->net_up = false;
    safe_copy(sys->net_name, sizeof(sys->net_name), "offline");
    safe_copy(sys->net_ip, sizeof(sys->net_ip), "No IP");

    struct ifaddrs *ifaddr = NULL;
    if (getifaddrs(&ifaddr) == 0) {
        for (struct ifaddrs *ifa = ifaddr; ifa != NULL; ifa = ifa->ifa_next) {
            if (!ifa->ifa_addr || ifa->ifa_addr->sa_family != AF_INET) continue;
            if ((ifa->ifa_flags & IFF_LOOPBACK) || !(ifa->ifa_flags & IFF_UP)) continue;
            struct sockaddr_in *sa = (struct sockaddr_in *)ifa->ifa_addr;
            if (inet_ntop(AF_INET, &sa->sin_addr, sys->net_ip, sizeof(sys->net_ip))) {
                safe_copy(sys->net_name, sizeof(sys->net_name), ifa->ifa_name);
                sys->net_up = true;
                break;
            }
        }
        freeifaddrs(ifaddr);
    }

    /* Check Bluetooth presence via /sys/class/bluetooth */
    sys->bt_on = false;
    DIR *bt = opendir("/sys/class/bluetooth");
    if (bt) {
        struct dirent *ent;
        while ((ent = readdir(bt)) != NULL) {
            if (strncmp(ent->d_name, "hci", 3) == 0) {
                sys->bt_on = true;
                break;
            }
        }
        closedir(bt);
    }
}

static void collect_weather_cache(struct spiral_sys_metrics *sys, const struct spiral_config *cfg) {
    char buf[256];
    read_first_line(cfg->weather_cache_path, buf, sizeof(buf));
    if (buf[0]) {
        safe_copy(sys->weather_summary, sizeof(sys->weather_summary), buf);
        char *sp = strchr(buf, ' ');
        if (sp) {
            size_t len = (size_t)(sp - buf);
            if (len >= sizeof(sys->weather_temp)) len = sizeof(sys->weather_temp) - 1;
            memcpy(sys->weather_temp, buf, len);
            sys->weather_temp[len] = '\0';
        } else {
            safe_copy(sys->weather_temp, sizeof(sys->weather_temp), buf);
        }
    } else {
        safe_copy(sys->weather_temp, sizeof(sys->weather_temp), "--°");
        safe_copy(sys->weather_summary, sizeof(sys->weather_summary), "No forecast");
    }
}

static void fill_widget_clock(struct spiral_widget_snapshot *snap, const struct tm *tm_now) {
    strftime(snap->headline, sizeof(snap->headline), "%H:%M", tm_now);
    strftime(snap->subline, sizeof(snap->subline), "%a, %d %b %Y", tm_now);
    strftime(snap->detail[1], sizeof(snap->detail[1]), "%a, %d %b", tm_now);
    if (tm_now->tm_hour < 12) safe_copy(snap->badge, sizeof(snap->badge), "Morning");
    else if (tm_now->tm_hour < 17) safe_copy(snap->badge, sizeof(snap->badge), "Afternoon");
    else if (tm_now->tm_hour < 21) safe_copy(snap->badge, sizeof(snap->badge), "Evening");
    else safe_copy(snap->badge, sizeof(snap->badge), "Night");

    double day_progress = (tm_now->tm_hour * 60.0 + tm_now->tm_min) / 1440.0;
    snap->meter = day_progress;
    snprintf(snap->detail[0], sizeof(snap->detail[0]), "Day %d of year", tm_now->tm_yday + 1);
    snap->detail_count = 2;
    snap->urgency = (tm_now->tm_hour >= 6 && tm_now->tm_hour <= 9) ? 0.55 : 0.30;
}

static void fill_widget_system(struct spiral_widget_snapshot *snap, const struct spiral_sys_metrics *sys) {
    snprintf(snap->headline, sizeof(snap->headline), "%.0f%% CPU", sys->cpu_pct);
    snprintf(snap->subline, sizeof(snap->subline), "RAM %.0f%% · %d/%d MB",
             sys->mem_pct, sys->mem_used_mb, sys->mem_total_mb);
    snap->meter = sys->cpu_pct / 100.0;

    if (sys->battery_pct >= 0) {
        snprintf(snap->badge, sizeof(snap->badge), "%d%%%s", sys->battery_pct,
                 sys->battery_charging && sys->battery_pct < 100 ? " charging" : "");
        snprintf(snap->detail[0], sizeof(snap->detail[0]), "Load %.2f · Battery %d%%",
                 sys->load1, sys->battery_pct);
        snap->detail_count = 1;
        if (sys->battery_pct <= 20 && !sys->battery_charging) {
            snap->urgency = 0.95;
            snap->is_alert = true;
        } else if (sys->cpu_pct >= 80.0 || sys->mem_pct >= 85.0) {
            snap->urgency = 0.80;
            snap->is_alert = true;
        } else {
            snap->urgency = 0.35;
        }
    } else {
        safe_copy(snap->badge, sizeof(snap->badge), "AC");
        snprintf(snap->detail[0], sizeof(snap->detail[0]), "Load avg %.2f", sys->load1);
        snap->detail_count = 1;
        snap->urgency = (sys->cpu_pct >= 80.0 || sys->mem_pct >= 85.0) ? 0.80 : 0.30;
        snap->is_alert = (snap->urgency >= 0.80);
    }
}

static void fill_widget_notes(struct spiral_widget_snapshot *snap,
                              struct spiral_sys_metrics *sys,
                              const struct spiral_config *cfg) {
    FILE *fp = fopen(cfg->notes_path, "r");
    int count = 0;
    snap->detail_count = 0;
    if (fp) {
        char line[SPIRAL_STR_MED];
        while (fgets(line, sizeof(line), fp)) {
            trim_nl(line);
            if (line[0] == '\0' || line[0] == '#') continue;
            if (snap->detail_count < 3) {
                safe_copy(snap->detail[snap->detail_count],
                          sizeof(snap->detail[0]), line);
                snap->detail_count++;
            }
            count++;
        }
        fclose(fp);
    }
    sys->note_count = count;
    if (count > 0) {
        snprintf(snap->headline, sizeof(snap->headline), "%d Task%s", count, count == 1 ? "" : "s");
        safe_copy(snap->subline, sizeof(snap->subline), snap->detail[0]);
        snprintf(snap->badge, sizeof(snap->badge), "Open");
        snap->urgency = count >= 3 ? 0.60 : 0.40;
    } else {
        safe_copy(snap->headline, sizeof(snap->headline), "No tasks");
        safe_copy(snap->subline, sizeof(snap->subline), "No open tasks");
        safe_copy(snap->badge, sizeof(snap->badge), "Ready");
        snap->urgency = 0.20;
    }
}

static void fill_widget_terminal(struct spiral_widget_snapshot *snap, const struct spiral_sys_metrics *sys) {
    char host[64] = "linux";
    gethostname(host, sizeof(host));
    snprintf(snap->headline, sizeof(snap->headline), "%s", host);
    snprintf(snap->subline, sizeof(snap->subline), "Shell · Load %.2f", sys->load1);
    safe_copy(snap->badge, sizeof(snap->badge), "TTY");
    const char *cwd = getenv("HOME");
    snprintf(snap->detail[0], sizeof(snap->detail[0]), "Home: %s", cwd ? cwd : "~");
    snap->detail_count = 1;
    snap->urgency = 0.45;
}

static void fill_widget_media(struct spiral_widget_snapshot *snap, const struct spiral_sys_metrics *sys) {
    if (sys->media_title[0] != '\0') {
        safe_copy(snap->headline, sizeof(snap->headline), sys->media_title);
        safe_copy(snap->subline, sizeof(snap->subline), sys->media_status[0] ? sys->media_status : "Media");
        safe_copy(snap->badge, sizeof(snap->badge), "Live");
        snap->urgency = 0.65;
    } else {
        safe_copy(snap->headline, sizeof(snap->headline), "Idle");
        safe_copy(snap->subline, sizeof(snap->subline), "Nothing playing");
        safe_copy(snap->badge, sizeof(snap->badge), "Audio");
        snap->urgency = 0.15;
    }
}

static void fill_widget_web(struct spiral_widget_snapshot *snap, const struct spiral_config *cfg) {
    FILE *fp = fopen(cfg->bookmarks_path, "r");
    int count = 0;
    snap->detail_count = 0;
    if (fp) {
        char line[SPIRAL_STR_MED];
        while (fgets(line, sizeof(line), fp)) {
            trim_nl(line);
            if (line[0] == '\0' || line[0] == '#') continue;
            if (snap->detail_count < 2) {
                safe_copy(snap->detail[snap->detail_count++], sizeof(snap->detail[0]), line);
            }
            count++;
        }
        fclose(fp);
    }
    if (count > 0) {
        snprintf(snap->headline, sizeof(snap->headline), "%d saved", count);
        safe_copy(snap->subline, sizeof(snap->subline), snap->detail[0]);
    } else {
        safe_copy(snap->headline, sizeof(snap->headline), "Open browser");
        safe_copy(snap->subline, sizeof(snap->subline), "Bookmarks & web");
    }
    safe_copy(snap->badge, sizeof(snap->badge), "Web");
    snap->urgency = 0.32;
}

static void fill_widget_network(struct spiral_widget_snapshot *snap, const struct spiral_sys_metrics *sys) {
    if (sys->net_up) {
        safe_copy(snap->headline, sizeof(snap->headline), sys->net_name);
        safe_copy(snap->subline, sizeof(snap->subline), sys->net_ip);
        safe_copy(snap->badge, sizeof(snap->badge), sys->bt_on ? "BT ON" : "Online");
        snap->urgency = 0.28;
    } else {
        safe_copy(snap->headline, sizeof(snap->headline), "Offline");
        safe_copy(snap->subline, sizeof(snap->subline), "No active link");
        safe_copy(snap->badge, sizeof(snap->badge), "Down");
        snap->urgency = 0.75;
        snap->is_alert = true;
    }
}

static void fill_widget_files(struct spiral_widget_snapshot *snap) {
    const char *home = getenv("HOME");
    if (!home) home = ".";
    DIR *d = opendir(home);
    int entries = 0;
    snap->detail_count = 0;
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            if (ent->d_name[0] == '.') continue;
            if (snap->detail_count < 2) {
                safe_copy(snap->detail[snap->detail_count++], sizeof(snap->detail[0]), ent->d_name);
            }
            entries++;
        }
        closedir(d);
    }
    snprintf(snap->headline, sizeof(snap->headline), "%d item%s", entries, entries == 1 ? "" : "s");
    snprintf(snap->subline, sizeof(snap->subline), "%d item%s in Home", entries, entries == 1 ? "" : "s");
    safe_copy(snap->badge, sizeof(snap->badge), "Files");
    snap->urgency = 0.24;
}

static void fill_widget_launcher(struct spiral_widget_snapshot *snap) {
    DIR *d = opendir("/usr/share/applications");
    int apps = 0;
    if (d) {
        struct dirent *ent;
        while ((ent = readdir(d)) != NULL) {
            const char *dot = strrchr(ent->d_name, '.');
            if (dot && strcmp(dot, ".desktop") == 0) apps++;
        }
        closedir(d);
    }
    snprintf(snap->headline, sizeof(snap->headline), "%d Apps", apps);
    snprintf(snap->subline, sizeof(snap->subline), "%d installed", apps);
    safe_copy(snap->badge, sizeof(snap->badge), "Launch");
    snap->urgency = 0.22;
}

static void fill_widget_weather(struct spiral_widget_snapshot *snap,
                                const struct spiral_sys_metrics *sys,
                                const struct spiral_config *cfg) {
    safe_copy(snap->headline, sizeof(snap->headline),
              sys->weather_temp[0] ? sys->weather_temp : "--°");
    safe_copy(snap->subline, sizeof(snap->subline),
              sys->weather_summary[0] ? sys->weather_summary : "No forecast");
    safe_copy(snap->badge, sizeof(snap->badge),
              cfg->weather_location[0] ? cfg->weather_location : "Local");
    snap->urgency = 0.22;
}

static void fill_widget_notifications(struct spiral_widget_snapshot *snap,
                                      const struct spiral_notify_store *n) {
    int count = n ? n->count : 0;
    if (count) {
        snprintf(snap->headline, sizeof(snap->headline), "%d notification%s", count, count == 1 ? "" : "s");
        safe_copy(snap->subline, sizeof(snap->subline), n->items[0].summary);
        for (int i = 0; i < count; i++) snap->is_alert |= n->items[i].critical;
        snap->urgency = snap->is_alert ? 0.90 : 0.55;
    } else {
        safe_copy(snap->headline, sizeof(snap->headline), "No notifications");
        safe_copy(snap->subline, sizeof(snap->subline),
                  n && n->do_not_disturb ? "Do not disturb" : "All clear");
        snap->urgency = 0.10;
    }
    safe_copy(snap->badge, sizeof(snap->badge), "Inbox");
}

static void fill_widget_ai(struct spiral_widget_snapshot *snap,
                           const struct spiral_widget_store *store,
                           const struct spiral_config *cfg,
                           int interaction_count) {
    if (store->llm_online) {
        safe_copy(snap->headline, sizeof(snap->headline), "Hybrid LLM");
        safe_copy(snap->badge, sizeof(snap->badge), spiral_llm_provider_to_str(cfg->llm.provider));
    } else {
        safe_copy(snap->headline, sizeof(snap->headline), "Local ML");
        safe_copy(snap->badge, sizeof(snap->badge), "Offline");
    }

    if (store->ai_insight[0] != '\0') {
        safe_copy(snap->subline, sizeof(snap->subline), store->ai_insight);
    } else if (store->ai_status[0] != '\0') {
        safe_copy(snap->subline, sizeof(snap->subline), store->ai_status);
    } else {
        safe_copy(snap->subline, sizeof(snap->subline), "Press / to prompt");
    }

    snprintf(snap->detail[0], sizeof(snap->detail[0]), "%d interactions learned", interaction_count);
    snap->detail_count = 1;
    snap->urgency = store->llm_online ? 0.50 : 0.35;
}

void spiral_widgets_init(struct spiral_widget_store *store) {
    memset(store, 0, sizeof(*store));
    safe_copy(store->ai_status, sizeof(store->ai_status), "Ready · click or press /");

    for (int i = 0; i < SPIRAL_MAX_WIDGETS; i++) {
        store->data[i].meter = -1.0;
    }
}

void spiral_widgets_refresh(struct spiral_widget_store *store,
                            const struct spiral_config *cfg,
                            const char *llm_hints[SPIRAL_MAX_WIDGETS],
                            int interaction_count) {
    time_t now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);

    collect_cpu_mem_load(&store->sys);
    collect_battery(&store->sys);
    collect_network(&store->sys);
    collect_weather_cache(&store->sys, cfg);

    for (size_t i = 0; i < cfg->widget_count; i++) {
        struct spiral_widget_snapshot *snap = &store->data[i];
        memset(snap, 0, sizeof(*snap));
        snap->meter = -1.0;

        switch (cfg->widgets[i].kind) {
        case WIDGET_CLOCK: fill_widget_clock(snap, &tm_now); break;
        case WIDGET_SYSTEM: fill_widget_system(snap, &store->sys); break;
        case WIDGET_NOTES: fill_widget_notes(snap, &store->sys, cfg); break;
        case WIDGET_TERMINAL: fill_widget_terminal(snap, &store->sys); break;
        case WIDGET_MEDIA: fill_widget_media(snap, &store->sys); break;
        case WIDGET_WEB: fill_widget_web(snap, cfg); break;
        case WIDGET_NETWORK: fill_widget_network(snap, &store->sys); break;
        case WIDGET_FILES: fill_widget_files(snap); break;
        case WIDGET_LAUNCHER: fill_widget_launcher(snap); break;
        case WIDGET_WEATHER: fill_widget_weather(snap, &store->sys, cfg); break;
        case WIDGET_NOTIFICATIONS: fill_widget_notifications(snap, store->notifications); break;
        case WIDGET_AI: fill_widget_ai(snap, store, cfg, interaction_count); break;
        case WIDGET_SETTINGS:
            safe_copy(snap->headline, sizeof(snap->headline), "Settings");
            safe_copy(snap->subline, sizeof(snap->subline), "Configure Spiral");
            safe_copy(snap->badge, sizeof(snap->badge), "Config");
            snprintf(snap->detail[0], sizeof(snap->detail[0]), "%zu widgets · %d max",
                     cfg->widget_count, cfg->max_cells);
            snap->detail_count = 1;
            snap->urgency = 0.25;
            break;
        case WIDGET_CUSTOM:
        default:
            safe_copy(snap->headline, sizeof(snap->headline), cfg->widgets[i].title);
            safe_copy(snap->subline, sizeof(snap->subline), "Custom widget");
            safe_copy(snap->badge, sizeof(snap->badge), "Custom");
            snap->urgency = 0.20;
            break;
        }

        if (llm_hints && llm_hints[i] && llm_hints[i][0] != '\0' &&
            cfg->widgets[i].kind != WIDGET_AI) {
            safe_copy(snap->detail[0], sizeof(snap->detail[0]), llm_hints[i]);
            if (snap->detail_count < 1) snap->detail_count = 1;
        }
    }
}

void spiral_widgets_format_context(const struct spiral_widget_store *store,
                                   char *buf, size_t cap) {
    time_t now = time(NULL);
    struct tm tm_now;
    localtime_r(&now, &tm_now);
    char tbuf[64];
    strftime(tbuf, sizeof(tbuf), "%Y-%m-%d %H:%M (%A)", &tm_now);

    snprintf(buf, cap, "time=%s cpu=%.0f%% mem=%.0f%% bat=%d%%",
             tbuf, store->sys.cpu_pct, store->sys.mem_pct, store->sys.battery_pct);
}
