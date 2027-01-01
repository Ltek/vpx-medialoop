#!/usr/bin/env bash
# Tests what can run off Windows: OwnScreen(), taken from src/MediaLoop.cpp as it is, against real files.
set -euo pipefail
cd "$(dirname "$0")/.."
T=$(mktemp -d); trap 'rm -rf "$T"' EXIT
{
  echo '#include <filesystem>'; echo '#include <fstream>'; echo '#include <string>'; echo '#include <cstdio>'; echo '#include <algorithm>'
  echo 'namespace fs = std::filesystem; using std::string;'
  echo 'static string PathUtf8(const fs::path& p) { return p.string(); }'
  sed -n '/^static string Trim(const string& s)$/,/^}$/p' src/MediaLoop.cpp
  sed -n '/^static string Lower(string s)$/,/^}$/p' src/MediaLoop.cpp
  sed -n '/^static string OwnScreen(const fs::path& tablePath, int window)$/,/^}$/p' src/MediaLoop.cpp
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
   is(OwnScreen(d / "Batman66_1.2.24.vpx", 0), "Batman66_1.2.24.directb2s", "own backglass");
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
   std::printf(bad ? "%d failed\n" : "all passed\n", bad);
   return bad != 0;
}
CPP
} > "$T/t.cpp"
c++ -std=c++20 -Wall -o "$T/t" "$T/t.cpp"
mkdir "$T/tables"; "$T/t" "$T/tables"
