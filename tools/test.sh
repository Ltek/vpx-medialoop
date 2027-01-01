#!/usr/bin/env bash
# Tests what can run off Windows: OwnScreen(), taken from src/MediaLoop.cpp as it is, against real files.
set -euo pipefail
cd "$(dirname "$0")/.."
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
{
  echo '#include <filesystem>'; echo '#include <fstream>'; echo '#include <string>'; echo '#include <cstdio>'; echo '#include <algorithm>'
  echo '#include <vector>'; echo '#include <random>'; echo '#include <cstdlib>'
  echo 'namespace fs = std::filesystem; using std::string; using std::vector;'
  echo 'static string PathUtf8(const fs::path& p) { return p.string(); }'
  sed -n '/^static string Trim(const string& s)$/,/^}$/p' src/MediaLoop.cpp
  sed -n '/^static string Lower(string s)$/,/^}$/p' src/MediaLoop.cpp
  sed -n '/^static string OwnScreen(const fs::path& tablePath, int window)$/,/^}$/p' src/MediaLoop.cpp
  sed -n '/^struct Timing$/,/^};$/p' src/MediaLoop.cpp
  for f in 'static bool ParseNumber' 'static Timing ParseTiming' 'static vector<Timing> ParseTimings' 'static vector<size_t> RoundOrder' 'static double PictureSeconds'; do
    sed -n "/^$f(/,/^}$/p" src/MediaLoop.cpp
  done
  cat <<'CPP'
static int bad = 0;
static void is(const string& got, const string& want, const char* what) {
   if (got != want) { std::printf("FAIL %s: got '%s', want '%s'\n", what, got.c_str(), want.c_str()); bad++; }
}
int main(int, char** argv) {
   const fs::path d = argv[1];
   auto put = [&](const char* name, const char* text) { std::ofstream(d / name, std::ios::binary) << text; };
   // Batman 66 SLE: its own B2S and a VPMU .nix with a ScoreView layout (the user's)
   put("Batman66_1.2.24.vpx", "x");
   put("Batman66_1.2.24.directb2s", "<B2S/>");
   put("Batman66_1.2.24.nix", "- ScoreView\r\n\tWidth: 1360\r\n\tHeight: 768\r\n\tFit: Contain\r\n");
   // a B2S is not the table's own screen to keep: on the Backglass the priorities decide (the user's rule)
   is(OwnScreen(d / "Batman66_1.2.24.vpx", 0), "", "b2s: priority decides");
   is(OwnScreen(d / "Batman66_1.2.24.vpx", 1), "Batman66_1.2.24.nix", "own ScoreView");
   is(OwnScreen(d / "Batman66_1.2.24.vpx", 2), "", "topper: never the table's");
   // a table with neither: MediaLoop plays its media as before
   put("Medieval Madness.vpx", "x");
   is(OwnScreen(d / "Medieval Madness.vpx", 0), "", "no b2s");
   is(OwnScreen(d / "Medieval Madness.vpx", 1), "", "no nix");
   // a .nix for the Backglass only does not cover the ScoreView; case and spaces do not matter
   put("Other.vpx", "x");
   put("Other.nix", "- Backglass\n\tWidth: 1280\n");
   is(OwnScreen(d / "Other.vpx", 1), "", "nix without a ScoreView layout");
   put("Other.nix", "- Backglass\n  -   scoreview\n");
   is(OwnScreen(d / "Other.vpx", 1), "Other.nix", "ScoreView layout, lower case");
   // a .directb2s named otherwise is not the one B2S loads for this table
   put("Other Name.directb2s", "<B2S/>");
   is(OwnScreen(d / "Other.vpx", 0), "", "b2s of another name");
   // run times: every form, in order, extras ignored, missing ones the default
   auto kind = [](const char* v) { return ParseTiming(v).kind; };
   is(std::to_string(kind("7")), std::to_string(Timing::Seconds), "7");
   is(std::to_string(ParseTiming("2.5").a), std::to_string(2.5), "2.5 s");
   is(std::to_string(kind("")), std::to_string(Timing::Default), "empty");
   is(std::to_string(kind("0")), std::to_string(Timing::Default), "0 is the default");
   is(std::to_string(ParseTiming("0").bad), "0", "0 is not bad");
   is(std::to_string(kind("e")) + std::to_string(kind(" E ")), std::to_string(Timing::End) + std::to_string(Timing::End), "E, any case, spaces");
   is(std::to_string(kind("S")), std::to_string(Timing::Stay), "S");
   const Timing r = ParseTiming("R4-10");
   is(std::to_string(r.kind) + " " + std::to_string((int)r.a) + " " + std::to_string((int)r.b), std::to_string(Timing::Random) + " 4 10", "R4-10");
   is(std::to_string(ParseTiming("r10-4").bad), "1", "R10-4 is bad");
   is(std::to_string(ParseTiming("L3").kind) + std::to_string(ParseTiming("L3").n), std::to_string(Timing::Loop) + "3", "L3");
   is(std::to_string(ParseTiming("L0").bad) + std::to_string(ParseTiming("L1.5").bad), "11", "L0, L1.5 are bad");
   const Timing o = ParseTiming("OR3-6");
   is(std::to_string(o.once) + std::to_string(o.kind), "1" + std::to_string(Timing::Random), "OR3-6");
   is(std::to_string(ParseTiming("O").once) + std::to_string(ParseTiming("O").kind), "1" + std::to_string(Timing::Default), "O alone");
   is(std::to_string(ParseTiming("O5").a), std::to_string(5.0), "O5");
   is(std::to_string(ParseTiming("X").bad) + std::to_string(ParseTiming("X").kind), "1" + std::to_string(Timing::Default), "X: bad, default");
   is(std::to_string(ParseTiming("-3").bad), "1", "negative is bad");
   const vector<Timing> ts = ParseTimings("OE, 8, R4-10, L2, S, 99, 99", 5);  // 7 values, 5 files: extras ignored
   is(std::to_string(ts.size()) + std::to_string(ts[0].once) + std::to_string(ts[4].kind), "51" + std::to_string(Timing::Stay), "list");
   const vector<Timing> few = ParseTimings("3", 3);  // 1 value, 3 files: the rest the default
   is(std::to_string(few[0].kind) + std::to_string(few[2].kind), std::to_string(Timing::Seconds) + std::to_string(Timing::Default), "fewer values");
   is(std::to_string(ParseTimings("", 2)[1].kind), std::to_string(Timing::Default), "no Seconds at all");
   // rounds: all files first, then without the once ones; shuffled, the once ones first
   std::mt19937 rng(7);
   auto join = [](const vector<size_t>& v) { string s; for (size_t i : v) s += std::to_string(i); return s; };
   const vector<Timing> once = ParseTimings("O,,O,", 4);
   is(join(RoundOrder(once, 0, false, rng)), "0123", "round 0 in order");
   is(join(RoundOrder(once, 1, false, rng)), "13", "later rounds skip once");
   const string sh = join(RoundOrder(once, 0, true, rng));
   is(sh.substr(0, 2), "02", "shuffled: once files first");
   is(std::to_string(sh.size()), "4", "shuffled: every file");
   is(join(RoundOrder(ParseTimings("O,O", 2), 1, false, rng)), "", "only once files: nothing left");
   // a picture's time
   is(std::to_string((int)PictureSeconds(ParseTiming(""), 10, rng)), "10", "picture default");
   is(std::to_string((int)PictureSeconds(ParseTiming("L3"), 10, rng)), "30", "picture L3");
   is(std::to_string(PictureSeconds(ParseTiming("S"), 10, rng) < 0), "1", "picture S stays");
   const double rr = PictureSeconds(ParseTiming("R4-10"), 10, rng);
   is(std::to_string(rr >= 4 && rr <= 10), "1", "picture R4-10 in range");
   std::printf(bad ? "%d failed\n" : "all passed\n", bad);
   return bad != 0;
}
CPP
} > "$T/t.cpp"
c++ -std=c++20 -Wall -o "$T/t" "$T/t.cpp"
mkdir "$T/tables"; "$T/t" "$T/tables"
