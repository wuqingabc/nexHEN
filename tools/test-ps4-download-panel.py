#!/usr/bin/env python3
"""Compile the real ShellUI panel against a patched Itemzflow, without a console."""
from pathlib import Path
import argparse
import subprocess
import tempfile
import xml.etree.ElementTree as ET

parser = argparse.ArgumentParser()
parser.add_argument("ps4", type=Path, help="ludora-ps4 checkout with patches applied")
args = parser.parse_args()
app = args.ps4.resolve() / "upstream/Itemzflow/itemzflow"
ui = Path(__file__).resolve().parents[1] / "source/shellui"
download = (ui / "toolbox/source/download.cpp").read_text()
helpers = (ui / "mono/headers/helpers.h").read_text()
overlay = (ui / "features/source/overlay.cpp").read_text()
service = (app / "source/nasflow_background_store.cpp").read_text()
xml = ET.parse(ui / "toolbox/xml/download.xml")
assert xml.find("setting_list").get("console") in (None, "ps4"), "PS4 cannot see the panel"
assert len(xml.findall(".//list")) == 3
translations = (ui.parent / "common/source/i18n.cpp").read_text()
for row in xml.iter():
    for name in ("title", "detail"):
        if row.get(name):
            assert '"' + row.get(name) + '"' in translations, row.get(name)
assert ET.parse(ui / "toolbox/xml/toolbox.xml").find("include[@file='download.xml']") is not None
menu = (ui / "toolbox/source/menu.cpp").read_text()
assert '"id_ludora_download_game"' in menu and 'return kLudoraDownloadFile;' in menu
# Both versions put the download link after the game rows and the shared XML
# entries. PS4 needs its own row ID since both links share one document.
game = menu[menu.index("void append_page("):menu.index("void add_hen_debug_section(")]
assert (game.index("append_cheats(doc, list)") < game.index("for (const ToolboxItem &item")
        < game.index('"id_ludora_download_game"') < game.index("append_item(doc, list, downloads,")), \
    "Share must follow PS5 game tools order"
assert "Game Tools" in menu[menu.index("std::string item_title"):menu.index("std::string item_detail")]
cheats = (ui / "toolbox/source/cheats.cpp").read_text()
title = cheats[cheats.index("std::string cheat_page_title()"):].partition("\n}")[0]
assert 'tr("Game Tools")' in title and "#if" not in title
for running in (True, False):
    rows = ET.parse(ui / "toolbox/xml/cheats.xml").find("setting_list")
    visible = [r.get("id") for r in rows if r.get("when") in (None, "game" if running else "no_game")]
    assert visible == ["id_patches", "id_dl_cheats" if running else "id_dl_all_cheats", "id_config_cheats_source"]
assert game.count('item_for(kLudoraDownloadId)') == 1
assert 'ludora_download_xml()' in (ui / "toolbox/source/page_detours.cpp").read_text()
assert 'page == kLudoraDownloadId' in (ui / "toolbox/source/pages.cpp").read_text()
assert {i.get("id") for i in xml.findall(".//button")} >= {
    "id_ludora_dl_pause", "id_ludora_dl_resume", "id_ludora_dl_restore", "id_ludora_dl_hud_preview"}
preamble = r'''
#include <algorithm>
#include <atomic>
#include <cassert>
#include <cstdio>
#include <cstring>
#include <string>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include "json.hpp"
#include "nasflow_background_scope.hpp"
#include "nasflow_background_download.hpp"
#include "nasflow_download_toolbox.hpp"
#include <fcntl.h>
#include <unistd.h>
#include <cerrno>
enum { INFO = 0, WARN = 1 };
bool block_mapping=false, readonly_panel=false, fail_payload=false;
bool partial_read=false, interrupt_issue=false;
int primary_error=0, user_data_opens=0, flag_error=0;
int panel_open(const char *file, int flags) {
    // Keep the two PS4 names distinct, then resolve both to the fixture's
    // single daemon-owned file. Never open an absolute console path on host.
    assert((flags & O_NOFOLLOW) && (flags & O_NONBLOCK) && !(flags & (O_CREAT | O_TRUNC)));
    if (!strcmp(file, "/data/ludora/download-service/ps4-panel-v1.ctl")) {
        if (primary_error) { errno=primary_error; return -1; }
    } else {
        assert(!strcmp(file, "/user/data/ludora/download-service/ps4-panel-v1.ctl"));
        ++user_data_opens;
    }
    if (readonly_panel && (flags & O_ACCMODE) != O_RDONLY) { errno=EACCES; return -1; }
    if (flag_error && (flags & O_CLOEXEC)) { errno=flag_error; return -1; }
    return open("./download-service/ps4-panel-v1.ctl", flags);
}
void *panel_map(void *a,size_t n,int prot,int flags,int fd,off_t off) {
    if (block_mapping) { errno=ENODEV; return MAP_FAILED; }
    return mmap(a,n,prot,flags,fd,off);
}
ssize_t panel_write(int fd,const void *buf,size_t n,off_t off) {
    if (fail_payload && off==48) { errno=EIO; return -1; }
    if (interrupt_issue && off==24) {
        uint64_t zero=0;
        assert(pwrite(fd,&zero,sizeof(zero),0)==sizeof(zero));
    }
    return pwrite(fd,buf,n,off);
}
ssize_t panel_read(int fd,void *buf,size_t n,off_t off) {
    return pread(fd,buf,partial_read?n-1:n,off);
}
#define open panel_open
#define mmap panel_map
#define pwrite panel_write
#define pread panel_read
void hen_log(int, const char *, ...) {}
unsigned notifications = 0;
void notify(const char *, ...) { ++notifications; }
const char *tr(const char *text) { return text; }
#define __ORBIS__ 1
#define NF_DIR "."
'''
# Simulate console services and the StoreJob queue. Keep the production
# session, command dispatcher, control layout and file mapping intact.
fixture = r'''
namespace nf_bg {
using Json = nlohmann::json;
std::atomic<bool> loaded{true}, binding_valid{true};
std::atomic<int> owner{4};
std::atomic<uint64_t> instance{908}, effective{0};
int foreground = 4, saved = -1, starts = 0, pauses = 0;
bool pin_required = false, sleeping = false, lookup_ok = true;
int64_t clock_offset = 0;
int64_t test_ms() { return mono_ms() + clock_offset; }
bool standby() { return sleeping; }
bool current_command_owner(int who, uint64_t epoch) { return foreground == who && instance == epoch; }
bool active_command_scope(int who, uint64_t epoch) {
    return binding_valid && loaded && current_command_owner(who, epoch);
}
void *(*deferred)(void *) = nullptr;
bool launch(void *(*fn)(void *), size_t) { deferred = fn; return true; }
bool fetch_download_resume_access(bool &pin) { pin = pin_required; return lookup_ok; }
bool write_int(const char *, int value) { saved = value; return true; }
ScopeGate download_scope_gate;
std::mutex policy_mutex;
Policy policy;
toolbox::View observed;
toolbox::View toolbox::current_job() { return observed; }
bool integer(const Json &j, const char *key) { return j.contains(key) && j[key].is_number_integer(); }
constexpr char default_path[] = "default";
constexpr char hud_path[] = "hud";
toolbox::Hud saved_hud;
void sample_rate(int64_t now) { effective = policy.sample(Scene::game, now); }
Json dispatch(const std::string &action, const Json &args) {
    assert(args.at("local") == observed.local && args.at("job") == observed.server &&
           args.at("store") == observed.store);
    if (action == "start") ++starts;
    else if (action == "pause") ++pauses;
    else assert(false);
    return true;
}
'''
# Run the renderer with an in-memory widget tree. PS4 scene visibility and
# the settings page are independent, so preview must wait for both.
widgets = r'''
struct MonoObject { unsigned id; float x = 0, y = 0; };
MonoObject objects[] = {{0}, {1}, {2}, {3}, {4}};
bool in_settings = false;
struct MonoRoot { MonoObject *p; MonoObject *get() const { return p; } };
unsigned keep(MonoObject *o) { return o->id; }
MonoObject *handle_target(unsigned id) { return id ? objects + id : nullptr; }
void release_handle(unsigned *id) { *id = 0; }
void remove_widget(unsigned *id) { *id = 0; }
void remove_named(MonoObject *, const char *) {}
MonoObject *app_singleton(const char *, const char *) { return objects + 4; }
int mono_object_get_class(MonoObject *) { return 0; }
MonoObject *get_property_object(int, MonoObject *, const char *) { return in_settings ? objects + 4 : nullptr; }
constexpr float kScreenWidth = 1920, kScreenHeight = 1080, kMargin = 20;
float safe_area_ratio() { return 1; }
int widget_class() { return 0; }
int panel_class() { return 1; }
int label_class() { return 2; }
template<class T> T Get_Property(int, MonoObject *, const char *p) {
    return !strcmp(p, "Visible") ? 1 : !strcmp(p, "Width") ? kScreenWidth : kScreenHeight;
}
void Set_Property(int, MonoObject *, const char *, float) {}
void place(int, unsigned id, float x, float y) { objects[id].x = x; objects[id].y = y; }
MonoObject *create_panel(const char *, ...) { return objects + 2; }
MonoObject *create_label(const char *, ...) { return objects + 3; }
int create_ui_font(int, int, int) { return 0; }
bool widget_append_child(MonoObject *, MonoObject *) { return true; }
void set_text(MonoObject *, const char *) {}
'''
driver = r'''
int main(int argc, char **argv) {
    using namespace nf_bg::toolbox;
    (void)nf_bg::hud_path;
    assert(argc==2);
    assert(!mkdir(argv[1],0700) && !chdir(argv[1]));
    assert(!mkdir("download-service", 0700));
    assert(ludora_download_policy().mode < 0);
    auto *w = nf_bg::open_panel();
    assert(w && sizeof(*w) == sizeof(ld_bg_controls_with_stages));
    Panel panel(910);
    View v;
    v.local = "private"; v.active = true; v.action = Pause;
    v.done = 45; v.total = 100; v.bps = 2000000;
    auto publish = [&] { panel.publish(*w, v, now_ms(), 2, 8000000, 15, true); };
    publish();
    assert(ludora_download_policy().mode == 2 && ludora_download_duration() == 1);
    assert(ludora_download_status() == "Download progress 45% · 2.0 MB/s");
    auto *root = objects + 1;
    update_download_hud(root);
    assert(download_hud_root == 1 && download_hud_text == ludora_download_status());
    assert(objects[2].x == kMargin && objects[2].y == kScreenHeight-kMargin-40);
    update_download_hud(nullptr);
    assert(!download_hud_panel && !download_hud_label && !download_hud_root);
    // The game overlay must work with read-only access and without file mappings.
    readonly_panel=true;
    block_mapping=true;
    update_download_hud(root);
    assert(download_hud_root==1 && download_hud_text=="Download progress 45% · 2.0 MB/s");
    assert(ludora_download_action("id_ludora_dl_mode_full",""));
    assert(!w->request && !g_pending.request);
    // Progress values captured on the console. Use a fresh local monotonic timestamp.
    w->hud_settings=0xf0006400u;
    w->hud_done=6472333387ULL; w->hud_total=88531940212ULL; w->hud_bps=6241267;
    update_download_hud(root);
    assert(download_hud_text=="Download progress 7.3% · 6.2 MB/s");
    assert(!ludora_download_hud().hidden && ludora_download_hud().preset()==3);
    w->heartbeat=now_ms()-6000;
    update_download_hud(root);
    assert(!download_hud_root);
    publish();
    readonly_panel=false;
    flag_error=EINVAL;
    partial_read=true;
    assert(ludora_download_status().empty());
    partial_read=false;
    assert(!chmod(nf_bg::panel_path,0644));
    assert(ludora_download_status().empty());
    assert(!chmod(nf_bg::panel_path,0600));
    assert(ludora_download_status()=="Download progress 45% · 2.0 MB/s");
    fail_payload=true;
    assert(ludora_download_action("id_ludora_dl_mode_full",""));
    assert(!w->request && !g_pending.request);
    fail_payload=false;
    interrupt_issue=true;
    assert(ludora_download_action("id_ludora_dl_mode_full",""));
    assert(!w->request && !g_pending.request);
    interrupt_issue=false;
    publish();
    block_mapping=std::string(argv[1])=="plain";
    update_download_hud(nullptr);
    auto transfer = ludora_download_transfer();
    assert(transfer.action == LudoraTransferAction::Pause);
    auto ack = [&](Request req) {
        acknowledge(*w, req, true);
        g_pending.next_poll = 0;
        assert(!ludora_download_command_pending());
    };
    assert(ludora_download_action("id_ludora_dl_pause_" + std::to_string(transfer.target), ""));
    auto req = read_request(*w);
    assert(req.valid_at(now_ms()) && panel.matches(req, v));
    v.active = false; v.action = Resume;
    publish();
    ack(req);
    assert(ludora_download_status().empty());
    ludora_download_action("id_ludora_dl_pause_" + std::to_string(transfer.target), "");
    assert(w->request == w->reply);
    ludora_download_action("id_ludora_dl_resume_" + std::to_string(ludora_download_transfer().target), "");
    req = read_request(*w);
    assert(req.command == Resume && panel.matches(req, v));
    ack(req);
    ludora_download_action("id_ludora_dl_duration", "3");
    ludora_download_action("id_ludora_dl_mode", "4");
    req = read_request(*w);
    assert(req.mode() == 4 && req.minutes() == 60);
    ack(req);
    for (auto row : {"position_tr", "left", "down", "reset", "right"}) {
        ludora_download_action(std::string("id_ludora_dl_hud_") + row, "");
        req = read_request(*w);
        assert(req.serial != w->reply && panel.hud.change(req.command, req.argument));
        publish();
        ack(req);
        auto pos = ludora_download_hud();
        assert(pos.x == panel.hud.x && pos.y == panel.hud.y);
    }
    assert(ludora_download_hud().x == 1 && ludora_download_hud().y == 100);
    ludora_download_action("id_ludora_dl_hud_preview", "");
    assert(ludora_download_hud_text(false).empty());
    assert(ludora_download_hud_text(true) == "Download Overlay Preview");
    in_settings = true;
    update_download_hud(root);
    assert(!download_hud_panel && g_hud_preview_until == UINT64_MAX);
    in_settings = false;
    update_download_hud(root);
    assert(download_hud_panel && download_hud_text == "Download Overlay Preview");
    assert(g_hud_preview_until <= now_ms() + 8000);
    ludora_download_action("id_ludora_dl_hud", "0");
    req = read_request(*w);
    assert(panel.hud.change(req.command, req.argument));
    publish();
    ack(req);
    assert(ludora_download_hud().hidden && ludora_download_hud_text(true).empty());
    update_download_hud(root);
    assert(!download_hud_panel);
    v.action = 0; v.active = true; v.stage = Extract;
    publish();
    assert(ludora_download_status() == "Extracting 45%");
    v.stage = Install;
    publish();
    assert(ludora_download_status() == "Installing 45%");
    w->hud_progress_seq |= 1;
    assert(ludora_download_status().empty());
    w->heartbeat = 0;
    assert(ludora_download_policy().mode < 0 && ludora_download_status().empty());
    publish();
    primary_error = ENOENT;
    assert(ludora_download_status() == "Installing 45%");
    auto *other = nf_bg::open_panel();
    assert(other && ludora_download_policy().mode < 0);
    primary_error = 0;
    {
        using namespace nf_bg;
        PanelSession session(instance.load());
        observed = v;
        observed.action = Pause;
        observed.stage = Transfer;
        session.tick(*other);
        auto send = [&](const char *prefix) {
            assert(ludora_download_action(prefix + std::to_string(other->target), ""));
            assert(other->request != other->reply);
            session.tick(*other);
        };
        auto completed = [&](bool ok) {
            assert(other->request == other->reply && other->result == int(ok));
            g_pending.next_poll = 0;
            assert(!ludora_download_command_pending());
        };
        // Build 15: the dashboard saw ENOENT for both reads and writes
        // while the daemon kept publishing valid game progress.
        user_data_opens = 0;
        primary_error = EACCES;
        assert(ludora_download_status().empty());
        assert(ludora_download_action("id_ludora_dl_mode_full", ""));
        assert(!other->request && !g_pending.request && !user_data_opens);
        primary_error = ENOENT;
        update_download_hud(root);
        assert(download_hud_root && download_hud_text == "Download progress 45% · 2.0 MB/s");
        assert(!rename(panel_path, "offline"));
        update_download_hud(root);
        assert(!download_hud_root);
        assert(ludora_download_action("id_ludora_dl_hud","1"));
        assert(ludora_download_action("id_ludora_dl_mode_full",""));
        assert(!other->request && !g_pending.request);
        assert(!rename("offline", panel_path));
        readonly_panel = true;
        update_download_hud(root);
        assert(download_hud_root && ludora_download_policy().mode >= 0);
        assert(ludora_download_action("id_ludora_dl_hud","0"));
        assert(!other->request && !g_pending.request);
        readonly_panel = false;
        assert(!chmod(panel_path,0644));
        assert(ludora_download_status().empty());
        assert(!chmod(panel_path,0600));
        auto exercise_share = [&] {
            const auto before_commands = notifications;
            for (const auto *value : {"0","1"}) {
                assert(ludora_download_action("id_ludora_dl_hud",value));
                assert(other->request != other->reply && other->command == (*value == '1' ? Show : Hide));
                session.tick(*other);
                completed(true);
                update_download_hud(root);
                assert(bool(download_hud_root) == (*value == '1'));
            }
            auto change_mode = [&](const char *id, int mode) {
                assert(ludora_download_action(id,""));
                assert(other->request != other->reply && other->command == mode);
                session.tick(*other);
                completed(true);
                assert(ludora_download_policy().mode == mode);
            };
            change_mode("id_ludora_dl_mode_balanced", BG_BALANCED);
            change_mode("id_ludora_dl_mode_full", BG_FULL);
            assert(notifications == before_commands);
        };
        exercise_share();
        assert(user_data_opens);
        primary_error = 0;
        user_data_opens = 0;
        // Distinguish a missing path from an open-flag error reported as
        // ENOENT on both names. Use the original file for read and write.
        flag_error = ENOENT;
        {
            PanelAccess access;
            assert(access.data && fcntl(access.fd, F_GETFD) == FD_CLOEXEC);
        }
        update_download_hud(root);
        assert(download_hud_root && download_hud_text == "Download progress 45% · 2.0 MB/s");
        exercise_share();
        flag_error = 0;
        assert(ludora_download_policy().mode == BG_FULL && !user_data_opens);
        send("id_ludora_dl_pause_");
        completed(true);
        assert(pauses == 1);
        observed.active = false;
        observed.action = Resume;
        session.tick(*other);
        send("id_ludora_dl_resume_");
        assert(deferred && other->request != other->reply);
        const auto before = other->heartbeat;
        clock_offset = 6500;
        session.tick(*other);
        assert(other->heartbeat > before && !starts);
        deferred(nullptr);
        session.tick(*other);
        completed(true);
        assert(starts == 1);
        clock_offset = 0;
        session.tick(*other);
        for (int reason = 0; reason < 6; ++reason) {
            send("id_ludora_dl_resume_");
            pin_required = reason == 0;
            lookup_ok = reason != 1;
            if (reason == 2) ++observed.seq;
            if (reason == 3) foreground = 5;
            if (reason == 4) sleeping = true;
            if (reason == 5) ++instance;
            deferred(nullptr);
            session.tick(*other);
            completed(false);
            if (sleeping || foreground != 4) assert(!other->heartbeat && !other->target);
            sleeping = false;
            foreground = 4;
            session.tick(*other);
        }
        assert(starts == 1);
        ludora_download_action("id_ludora_dl_duration_30", "");
        ludora_download_action("id_ludora_dl_mode_online", "");
        session.tick(*other);
        completed(true);
        assert(policy.duration_minutes == 30 && ludora_download_duration() == 2);
        assert(ludora_download_policy().bytes_per_second == 1000000);
        ludora_download_action("id_ludora_dl_restore", "");
        session.tick(*other);
        completed(true);
        assert(!policy.temporary && !ludora_download_duration());
        ludora_download_action("id_ludora_dl_hud_position_tc", "");
        session.tick(*other);
        completed(true);
        assert(saved == 50 && ludora_download_hud().x == 50);
        assert(saved_hud.encode() == 50);
        // A write from the app must appear in the Share menu, and a stale
        // app edit must never overwrite a newer gameplay change.
        assert(execute("policy", {{"hud", 25699}, {"expected_hud", 50}}).at("ok") == true);
        session.tick(*other);
        assert(saved == 25699 && ludora_download_hud().x == 99 && ludora_download_hud().y == 100);
        assert(ludora_download_action("id_ludora_dl_hud_left", ""));
        session.tick(*other);
        completed(true);
        assert(saved == 25698 && saved_hud.encode() == 25698);
        assert(execute("policy", {{"hud", 0}, {"expected_hud", 25699}}).at("ok") == false);
        assert(execute("policy", {{"hud", 101}, {"expected_hud", 25698}}).at("ok") == false);
        assert(saved == 25698 && saved_hud.encode() == 25698);
        other->issued = 1;
        other->command = Hide;
        ++other->request;
        session.tick(*other);
        assert(!other->result && saved == 25698);
    }
    assert(!munmap(other, sizeof(*other)) && !munmap(w, sizeof(*w)));
    assert(!rename(nf_bg::panel_path,"original"));
    assert(!symlink("../original",nf_bg::panel_path));
    user_data_opens = 0;
    assert(ludora_download_policy().mode<0 && !user_data_opens);
    primary_error = ENOENT;
    assert(ludora_download_policy().mode<0);
    assert(!unlink(nf_bg::panel_path) && !rename("original",nf_bg::panel_path));
    assert(!truncate(nf_bg::panel_path, 64));
    assert(ludora_download_policy().mode < 0);
}
'''
with tempfile.TemporaryDirectory() as directory:
    code = preamble + helpers[helpers.index("struct LudoraDownloadPolicy"):helpers.index("#ifdef __ORBIS__", helpers.index("struct LudoraDownloadPolicy"))]
    code += download[download.index("#include <cerrno>"):]
    code += "\n#undef open\n#undef mmap\n#undef pwrite\n#undef pread\n"
    code += fixture
    if "static bool select_speed(" in service:
        code += r"""
constexpr char speed_path[] = "speed-v1";
bool write_record(const char *path, const std::string &data) {
    FILE *f = fopen(path, "w");
    if (!f) return false;
    const bool written = fwrite(data.data(), 1, data.size(), f) == data.size();
    return fclose(f) == 0 && written;
}
"""
        code += service[service.index("static bool select_speed("):service.index("static Json execute(")]
        driver = driver.replace("assert(!policy.temporary && !ludora_download_duration());", r"""
        assert(!policy.temporary && !ludora_download_duration());
        ludora_download_action("id_ludora_dl_mode_full", "");
        session.tick(*other);
        completed(true);
        policy = Policy{};
        load_speed(test_ms(), time(nullptr));
        assert(policy.mode == Mode::full && !policy.temporary);
        """)
    code += service[service.index("static Json execute("):service.index("static bool scope_transition(")]
    entry = service[service.index("constexpr char panel_path"):service.index("static void *panel_loop(void *) {")]
    code += entry.replace("mono_ms()", "test_ms()") + '}\n'
    test = Path(directory) / "panel.cpp"
    code += widgets + overlay[overlay.index("constexpr const char *kDownloadHudPanel"):overlay.index("struct Row {", overlay.index("void clear_download_hud()"))]
    code += overlay[overlay.index("namespace {\nfloat download_hud_axis"):overlay.index("void update_game_overlay()")]
    test.write_text(code + driver)
    subprocess.run(["c++", "-std=c++20", "-Wall", "-Wextra", "-Werror", "-Wno-deprecated-literal-operator", "-fsanitize=address,undefined",
                    "-I", str(app / "include"), str(test), "-o", "panel"], cwd=directory, check=True)
    for strategy in ("mapped", "plain"):
        subprocess.run(["./panel",strategy],cwd=directory,check=True)
print("PS4 download panel integration passed")
