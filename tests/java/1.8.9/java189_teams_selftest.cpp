#include "network/java/JavaTeams.hpp"
#include "network/java/JavaProtocol.hpp"
#include <cstdlib>
#include <iostream>
using namespace perlin::java;
static int checks;
static void Check(bool value) {
    ++checks;
    if (!value) {
        std::cerr << "team check " << checks << " failed\n";
        std::abort();
    }
}
static Writer Team(uint8_t color, uint8_t mode = 0, std::string_view name = "team") {
    Writer w;
    w.String(name);
    w.U8(mode);
    if (mode == 0 || mode == 2) {
        w.String("Display");
        w.String("[Prefix] ");
        w.String(" Suffix");
        w.U8(3);
        w.String("always");
        w.U8(color);
    }
    if (mode == 0 || mode == 3 || mode == 4) {
        w.Var(2);
        w.String("Player");
        w.String("\xf0\x9f\x8d\xab");
    }
    return w;
}
int main() {
    TeamBook book;
    TeamUpdate t;
    std::string_view error;
    for (int color = 0; color < 256; ++color) {
        auto w = Team(static_cast<uint8_t>(color));
        Reader r{w.bytes};
        Check(ConsumeTeamPacket(r, t, error) && r.ok && !r.Remaining() && error.empty());
        Check(t.color == (color < 16 ? color : -1) && t.members.size() == 2);
        book.Apply(t);
        Check(book.Format("\xf0\x9f\x8d\xab") == "[Prefix] \xf0\x9f\x8d\xab Suffix");
    }
    for (uint8_t mode = 1; mode <= 4; ++mode) {
        auto w = Team(21, mode);
        Reader r{w.bytes};
        Check(ConsumeTeamPacket(r, t, error) && t.mode == mode);
        book.Apply(t);
    }
    auto empty = Team(255, 0, "");
    Reader er{empty.bytes};
    Check(ConsumeTeamPacket(er, t, error));
    auto good = Team(21);
    Reader goodr{good.bytes};
    Check(ConsumeTeamPacket(goodr, t, error));
    book.Apply(t);
    for (size_t n = 0; n < good.bytes.size(); n++) {
        Reader cut{std::span<const uint8_t>(good.bytes).first(n)};
        TeamUpdate unchanged = t;
        Check(!ConsumeTeamPacket(cut, unchanged, error) && cut.ok && !cut.Remaining() && !error.empty());
        Check(unchanged.id == t.id && unchanged.members == t.members && unchanged.prefix == t.prefix);
    }
    auto extra = good;
    extra.U8(0xff);
    Reader trailing{extra.bytes};
    Check(!ConsumeTeamPacket(trailing, t, error) && trailing.ok && !trailing.Remaining() &&
          error == "team trailing data");
    Writer unknown;
    unknown.String("team");
    unknown.U8(6);
    Reader badMode{unknown.bytes};
    Check(!ConsumeTeamPacket(badMode, t, error) && badMode.ok && !badMode.Remaining() &&
          error == "team action");
    Writer excessive;
    excessive.String("team");
    excessive.U8(3);
    excessive.Var(16385);
    Reader badCount{excessive.bytes};
    Check(!ConsumeTeamPacket(badCount, t, error) && badCount.ok && !badCount.Remaining() &&
          error == "team member count");
    // A rejected scoreboard packet must not alter the next frame's reader or the team book.
    Writer keepalive;
    keepalive.Var(123456);
    for (int compression : {-1, 1, 256}) {
        Bytes stream = Frame(62, good.bytes, compression);
        auto bad = Frame(62, unknown.bytes, compression);
        auto next = Frame(0, keepalive.bytes, compression);
        stream.insert(stream.end(), bad.begin(), bad.end());
        stream.insert(stream.end(), next.begin(), next.end());
        size_t offset = 0;
        Bytes body;
        Check(Extract(stream, offset, body, compression) == Decode::Packet);
        Reader a{body};
        Check(a.Var() == 62 && ConsumeTeamPacket(a, t, error));
        book.Apply(t);
        Check(Extract(stream, offset, body, compression) == Decode::Packet);
        Reader b{body};
        Check(b.Var() == 62 && !ConsumeTeamPacket(b, t, error) && b.ok && !b.Remaining());
        Check(Extract(stream, offset, body, compression) == Decode::Packet);
        Reader c{body};
        Check(c.Var() == 0 && c.Var() == 123456 && c.ok && !c.Remaining());
        Check(book.Format("Player") == "[Prefix] Player Suffix");
    }
    std::cout << checks << " Java teams, reset colors and framed recovery checks passed\n";
}
