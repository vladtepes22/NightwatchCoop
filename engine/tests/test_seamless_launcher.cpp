#include "seamless_launcher.h"
#include "party/party_status.h"
#include "party/online_ask.h"
#include "net/json.h"
#include <cassert>
#include <filesystem>
#include <fstream>
#include <thread>
#include <windows.h>

static int quit_requests;
extern "C" void bbgpu_request_quit() { ++quit_requests; }
int main() {
    namespace fs=std::filesystem;
    using namespace party::status;
    char temp[MAX_PATH]; assert(GetTempPathA(sizeof(temp),temp));
    const fs::path root=fs::path(temp)/("bb-party-launcher-"+std::to_string(GetCurrentProcessId()));
    fs::create_directories(root);
    _putenv_s("BB_PARTY","host");
    _putenv_s("BB_GPU_USER_DIR",root.string().c_str());
    SetRole(Role::Host);
    SetState(State::Hosting,"Waiting for guests");
    SetLocalChalice(6219);
    SetMembers({{"Host",true,true,0,0,"Dream",true},{"Guest",true,false,30,1,"Cathedral",false,"8.8.4.4"}});
    // the ack a previous process of this game left (a party-loop restart): its commands are not applied again
    std::ofstream(root/"party_status.json") << "{\"role\":\"host\",\"cmd_q\":\"00000000aaaaaaaa\",\"cmd_seq\":5}";
    SeamlessLauncher::Poll();
    std::ifstream status(root/"party_status.json");
    const std::string text{std::istreambuf_iterator<char>(status),{}};
    json::Value value; std::string error;
    assert(json::parse(text,value,error));
    assert(json::str(value,"role")=="host");
    assert(json::num(value,"ng")==-1);  // online features: unknown until the world is up
    const auto& members=json::arr(value,"members");
    assert(members.size()==2 && json::str(members[1],"name")=="Guest");
    assert(json::num(members[1],"ping_ms")==30 && !json::flag(members[1],"in_world"));
    assert(json::num(members[0],"chalice")==6219 && json::num(members[1],"chalice")==0);
    assert(json::str(members[1],"addr")=="8.8.4.4" && json::str(members[0],"addr").empty());
    std::ofstream(root/"party_command.json") << "{\"action\":\"kick\",\"name\":\"Guest\"}";
    std::this_thread::sleep_for(std::chrono::milliseconds(550));
    SeamlessLauncher::Poll();
    Command command;
    assert(PopCommand(&command) && command.type==CommandType::Kick && command.name=="Guest");
    assert(!fs::exists(root/"party_command.json"));
    std::ofstream(root/"party_command.json") << "{\"action\":\"add_guest_code\",\"name\":\"BBG1-test\"}";
    std::this_thread::sleep_for(std::chrono::milliseconds(550));
    SeamlessLauncher::Poll();
    assert(PopCommand(&command) && command.type==CommandType::AddGuestCode && command.name=="BBG1-test");
    std::ofstream(root/"party_command.json") << "{\"action\":\"quit\"}";
    std::this_thread::sleep_for(std::chrono::milliseconds(550));
    SeamlessLauncher::Poll();
    assert(quit_requests==1);
    // online features: "moved" is a question now (join now? friends-review), queued like the others; a move_host one
    // parks (a banner, opened from the menu); online_host tells the title whether this join's host is live
    std::ofstream(root/"party_command.json") << "{\"action\":\"ask\",\"id\":\"0123abcd0123abcd\",\"kind\":\"moved\",\"who\":\"Ann\"}";
    std::this_thread::sleep_for(std::chrono::milliseconds(550));
    SeamlessLauncher::Poll();
    {
        party::online::Ask a;
        assert(party::online::PopAsk(&a) && a.kind==party::online::AskKind::Moved && a.who=="Ann");
    }
    std::ofstream(root/"party_command.json") << "{\"action\":\"ask\",\"id\":\"0123abcd0123abce\",\"kind\":\"move_host\",\"who\":\"Bob\"}";
    std::this_thread::sleep_for(std::chrono::milliseconds(550));
    SeamlessLauncher::Poll();
    {
        party::online::Ask a;
        assert(party::online::PopAsk(&a) && a.kind==party::online::AskKind::MoveHost && a.who=="Bob");
    }
    assert(party::online::GetHostWord()==party::online::HostWord::Unknown);
    _putenv("BB_ONLINE_JOIN_ID=0123456789abcdef");
    auto host_word = [&](const char* id, const char* live) {
        std::ofstream(root/"party_command.json") << "{\"action\":\"online_host\",\"id\":\"" << id << "\",\"live\":" << live << "}";
        std::this_thread::sleep_for(std::chrono::milliseconds(550));
        SeamlessLauncher::Poll();
        return party::online::GetHostWord();
    };
    assert(host_word("ffffffffffffffff","true")==party::online::HostWord::Unknown);  // another join's id: ignored
    assert(host_word("0123456789abcdef","true")==party::online::HostWord::Live);
    assert(host_word("0123456789abcdef","false")==party::online::HostWord::Gone);
    assert(host_word("0123456789abcdef","\"yes\"")==party::online::HostWord::Gone);  // not a bool: ignored
    status.close();  // the game's rename over party_status.json fails while a reader holds it open
    // the launcher's queue (online_commands_rules.h): claimed by a rename, the commands above the ack in seq order, acked
    auto poll=[&]{ std::this_thread::sleep_for(std::chrono::milliseconds(550)); SeamlessLauncher::Poll(); };
    auto ack=[&]{
        std::ifstream in(root/"party_status.json");
        const std::string t{std::istreambuf_iterator<char>(in),{}};
        json::Value v; std::string e;
        assert(json::parse(t,v,e));
        return json::str(v,"cmd_q")+"/"+std::to_string(static_cast<long long>(json::num(v,"cmd_seq")));
    };
    std::ofstream(root/"party_command.json") << "{\"v\":2,\"q\":\"00000000aaaaaaaa\",\"cmds\":["
        "{\"seq\":5,\"action\":\"add_guest_code\",\"name\":\"BBG1-Old\"},{\"seq\":7,\"action\":\"add_guest_code\",\"name\":\"BBG1-Second\"},"
        "{\"seq\":6,\"action\":\"add_guest_code\",\"name\":\"BBG1-First\"}]}";
    poll();
    assert(PopCommand(&command) && command.name=="BBG1-First");
    assert(PopCommand(&command) && command.name=="BBG1-Second");
    assert(!PopCommand(&command));
    assert(!fs::exists(root/"party_command.json") && !fs::exists(root/"party_command.claimed.json"));
    assert(ack()=="00000000aaaaaaaa/7");
    // sent again (no ack seen yet) with a new one: only the new one
    std::ofstream(root/"party_command.json") << "{\"v\":2,\"q\":\"00000000aaaaaaaa\",\"cmds\":["
        "{\"seq\":7,\"action\":\"add_guest_code\",\"name\":\"BBG1-Second\"},{\"seq\":8,\"action\":\"add_guest_code\",\"name\":\"BBG1-Third\"}]}";
    poll();
    assert(PopCommand(&command) && command.name=="BBG1-Third" && !PopCommand(&command));
    assert(ack()=="00000000aaaaaaaa/8");
    // a new launcher run: its 1 is applied
    std::ofstream(root/"party_command.json") << "{\"v\":2,\"q\":\"00000000bbbbbbbb\",\"cmds\":[{\"seq\":1,\"action\":\"quit\",\"name\":\"\"}]}";
    poll();
    assert(quit_requests==2 && ack()=="00000000bbbbbbbb/1");
    // online_host through the queue as well
    std::ofstream(root/"party_command.json") << "{\"v\":2,\"q\":\"00000000bbbbbbbb\",\"cmds\":[{\"seq\":2,\"action\":\"online_host\",\"id\":\"0123456789abcdef\",\"live\":true}]}";
    poll();
    assert(party::online::GetHostWord()==party::online::HostWord::Live && ack()=="00000000bbbbbbbb/2");
    fs::remove_all(root);
    puts("PASS: live roster serialization, member removal, graceful quit command, the moved question, the move request (queued like any question), online_host, the command queue (claim, order, ack, re-send)");
}
