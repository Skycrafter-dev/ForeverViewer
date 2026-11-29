#include "engine/core/cmw_nod.h"

#include <array>
#include <fstream>
#include <iostream>
#include <sstream>
#include <stdexcept>
#include <string>

namespace {
void Check(bool good, const char *message) { if (!good) throw std::runtime_error(message); }
struct Reader {
    std::vector<u32> words;
    std::size_t position = 0;
    explicit Reader(const std::string &hex) {
        Check(hex.size() % 8 == 0, "Invalid receiver fixture hex");
        for (std::size_t i = 0; i < hex.size(); i += 8) {
            u32 word = 0;
            for (unsigned j = 0; j < 4; ++j)
                word |= u32(std::stoul(hex.substr(i + j * 2, 2), nullptr, 16)) << (8 * j);
            words.push_back(word);
        }
    }
    u32 Word() { return words.at(position++); }
    void End() const { Check(position == words.size(), "Trailing receiver fixture data"); }
};
struct Fixture {
    struct Receiver : CMwNod {
        Fixture *fixture = nullptr;
        u32 id = 0, action = 0, argument = 0;
        void MwReceiveMessage(u32 *message, CMwNod *sender, u32 *data) override {
            Check(sender == &fixture->sender && data != nullptr, "Message sender/payload identity lost");
            auto &trace = fixture->trace;
            trace.insert(trace.end(), {id, *message, *data});
            const auto operation = action, arg = argument;
            action = 0;
            if (operation == 1) sender->MwAddReceiver(&fixture->receivers.at(arg));
            else if (operation == 2) sender->MwSubReceiver(&fixture->receivers.at(arg));
            else if (operation == 3) sender->MwSendMessage(arg, data);
            else if (operation == 5) *message = arg;
            else if (operation == 6) *data = arg;
            else if (operation == 7) {
                sender->MwSubReceiver(&fixture->receivers.at(arg)); sender->MwAddReceiver(this);
            } else Check(operation == 0, "Invalid receiver fixture action");
        }
    };
    CMwNod sender;
    std::array<Receiver, 8> receivers;
    std::vector<u32> trace;
    Fixture() {
        for (u32 i = 0; i < receivers.size(); ++i) {
            receivers[i].fixture = this; receivers[i].id = i; receivers[i].MwForceRef(42);
        }
    }
};
void Corpus(const char *path) {
    std::ifstream file(path); Check(bool(file), "Missing original receiver fixture");
    std::string line; unsigned cases = 0;
    while (std::getline(file, line)) {
        if (line.empty() || line.front() == '#') continue;
        std::istringstream fields(line); std::string input, output;
        Check(bool(fields >> input >> output), "Malformed receiver fixture");
        Reader in(input), expected(output);
        Check(in.Word() == expected.Word(), "Receiver fixture identity mismatch");
        Fixture fixture;
        const auto count = in.Word();
        for (u32 i = 0; i < count; ++i) {
            const auto op = in.Word(), a = in.Word(), b = in.Word(), c = in.Word();
            if (op == 1) fixture.sender.MwAddReceiver(&fixture.receivers.at(a));
            else if (op == 2) fixture.sender.MwSubReceiver(&fixture.receivers.at(a));
            else if (op == 3) { auto payload = b; fixture.sender.MwSendMessage(a, &payload); }
            else {
                Check(op == 4, "Invalid fixture command");
                fixture.receivers.at(a).action = b; fixture.receivers.at(a).argument = c;
            }
        }
        in.End();
        Check(fixture.trace.size() == expected.Word(), "Native callback count mismatch");
        for (auto word : fixture.trace) Check(word == expected.Word(), "Native callback trace mismatch");
        for (auto &receiver : fixture.receivers) {
            receiver.action = 0;
            Check(receiver.MwForceRef(0) == 42, "Receiver subscription changed node ownership");
        }
        fixture.trace.clear(); u32 payload = 0;
        fixture.sender.MwSendMessage(0, &payload);
        Check(fixture.trace.size() == 3 * expected.Word(), "Native active receiver count mismatch");
        for (std::size_t i = 0; i < fixture.trace.size(); i += 3)
            Check(fixture.trace[i] == expected.Word(), "Native active receiver order mismatch");
        expected.End(); ++cases;
    }
    Check(cases > 0, "Empty receiver fixture");
    std::cout << cases << " original receiver traces matched exactly\n";
}
void Controls() {
    Fixture fixture;
    CMwNod source;
    source.MwForceRef(42);
    source.MwAddReceiver(&fixture.receivers[0]);
    CMwNod copied(source);
    Check(copied.MwForceRef(0) == 0 && copied.fid == nullptr, "Node copy inherited identity/ownership");
    copied.MwSendMessage(0);
    Check(fixture.trace.empty(), "Node copy inherited source subscriptions");
    source.MwSubReceiver(&fixture.receivers[0]);
    bool rejected = false;
    try { fixture.sender.MwAddReceiver(nullptr); } catch (const std::invalid_argument &) { rejected = true; }
    Check(rejected, "Null receiver accepted");
    fixture.sender.MwSubReceiver(&fixture.receivers[0]);
    fixture.sender.MwAddReceiver(&fixture.receivers[0]);
    fixture.sender.MwAddReceiver(&fixture.receivers[1]);
    fixture.receivers[0].action = 2; fixture.receivers[0].argument = 0;
    fixture.receivers[1].action = 2; fixture.receivers[1].argument = 1;
    u32 payload = 0;
    // The last slot is read before it frees the buffer: this is still defined.
    fixture.sender.MwSendMessage(0, &payload);
    fixture.sender.MwAddReceiver(&fixture.receivers[0]);
    fixture.sender.MwAddReceiver(&fixture.receivers[0]);
    struct Clear : CMwNod {
        CMwNod *other = nullptr;
        void MwReceiveMessage(u32 *, CMwNod *sender, u32 *) override {
            sender->MwSubReceiver(this); sender->MwSubReceiver(other); sender->MwSubReceiver(other);
        }
    } clear;
    // Put Clear first; all three slots disappear in the first callback.
    CMwNod sender; clear.other = &fixture.receivers[0];
    sender.MwAddReceiver(&clear); sender.MwAddReceiver(clear.other); sender.MwAddReceiver(clear.other);
    rejected = false;
    try { sender.MwSendMessage(0); } catch (const std::logic_error &) { rejected = true; }
    Check(rejected, "Native freed-buffer read was guessed instead of rejected");
}
}
int main(int argc, char **argv) {
    try { Check(argc == 2, "Expected receiver fixture path"); Controls(); Corpus(argv[1]); return 0; }
    catch (const std::exception &error) { std::cerr << error.what() << '\n'; return 1; }
}
