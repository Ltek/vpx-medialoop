// license:GPLv3+
//
// VPX MediaLoop: a Visual Pinball X 10.9 plugin that loops a table's media (videos or pictures)
// on the Backglass, ScoreView (DMD / FullDMD) and Topper windows, with the live DMD drawn on top
// of the ScoreView media.  Works for every table, with or without a ROM.
//
// What plays where (per window, first match wins):
//   1. the table's own <table>.ini, section [Plugin.MediaLoop], key ScoreView / Backglass / Topper
//   2. the plugin settings (VPinballX.ini, section [Plugin.MediaLoop], same keys)
//   3. the defaults: medias\(ScoreView) *, medias\(Backglass) *, medias\(Topper) *
// A value is a list of files separated by '|', relative to the table folder or absolute, and a file
// name may hold * and ? wildcards.  Several files play one after another, then start over.  An
// empty value (or "none") shows nothing from MediaLoop on that window.
//
// Which renderer wins a window is VPX's usual priority: Priority.MediaLoop in [Backglass],
// [ScoreView] or [Topper] (VPinballX.ini or the table's .ini).  MediaLoop draws nothing (and lets the
// next renderer show) when the table has no media for that window.

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdio>
#include <cstring>
#include <cwctype>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <mutex>
#include <random>
#include <sstream>
#include <string>
#include <thread>
#include <vector>

#include "plugins/MsgPlugin.h"
#include "plugins/VPXPlugin.h"
#include "plugins/MediaPlugin.h"
#include "plugins/ControllerPlugin.h"
#include "plugins/LoggingPlugin.h"

#define MEDIALOOP_VERSION "2027.01.01.10"
#define ML_EXPORT extern "C" __declspec(dllexport)

namespace fs = std::filesystem;
using std::string;
using std::vector;

namespace MediaLoop
{

// ------------------------------------------------------------------------------------------------ strings

static std::wstring Widen(const string& s, UINT cp)
{
   if (s.empty())
      return {};
   const int n = MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), nullptr, 0);
   std::wstring w(n, L'\0');
   MultiByteToWideChar(cp, 0, s.data(), (int)s.size(), w.data(), n);
   return w;
}

static string Utf8(const std::wstring& w)
{
   if (w.empty())
      return {};
   const int n = WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), nullptr, 0, nullptr, nullptr);
   string s(n, '\0');
   WideCharToMultiByte(CP_UTF8, 0, w.data(), (int)w.size(), s.data(), n, nullptr, nullptr);
   return s;
}

static string PathUtf8(const fs::path& p) { return Utf8(p.wstring()); }

// Native narrow paths from VPX: the process code page (UTF-8 when the manifest opts in, else ANSI)
static fs::path PathFromNative(const char* s)
{
   if (s == nullptr || *s == '\0')
      return {};
   return fs::path(Widen(s, GetACP()));
}

static string Trim(const string& s)
{
   const char* ws = " \t\r\n";
   const size_t a = s.find_first_not_of(ws);
   if (a == string::npos)
      return {};
   const size_t b = s.find_last_not_of(ws);
   return s.substr(a, b - a + 1);
}

static string Lower(string s)
{
   for (char& c : s)
      if (c >= 'A' && c <= 'Z')
         c = (char)(c - 'A' + 'a');
   return s;
}

static std::wstring LowerW(std::wstring s)
{
   if (!s.empty())
      CharLowerBuffW(s.data(), (DWORD)s.size());
   return s;
}

static vector<string> Split(const string& s, char sep)
{
   vector<string> out;
   string cur;
   for (char c : s)
   {
      if (c == sep)
      {
         out.push_back(Trim(cur));
         cur.clear();
      }
      else
         cur += c;
   }
   out.push_back(Trim(cur));
   return out;
}

// Case-insensitive wildcard match (* and ?)
static bool WildMatch(const wchar_t* pat, const wchar_t* str)
{
   const wchar_t *starP = nullptr, *starS = nullptr;
   while (*str)
   {
      if (*pat == L'?' || towlower(*pat) == towlower(*str))
      {
         pat++;
         str++;
      }
      else if (*pat == L'*')
      {
         starP = pat++;
         starS = str;
      }
      else if (starP)
      {
         pat = starP + 1;
         str = ++starS;
      }
      else
         return false;
   }
   while (*pat == L'*')
      pat++;
   return *pat == 0;
}

// ------------------------------------------------------------------------------------------------ log

// Logs go to VPX's log (vpinball.log) through VPX's logging service, like the other plugins, and, when the
// LogFile setting is on, also to medialoop.log next to the DLL.
static std::mutex g_logMutex;
static fs::path g_logPath; // empty: no log file
static LoggingPluginAPI* g_loggingApi = nullptr;

static fs::path PluginFolder()
{
   HMODULE mod = nullptr;
   GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS | GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT, reinterpret_cast<LPCWSTR>(&PluginFolder), &mod);
   wchar_t buf[MAX_PATH * 4] = {};
   GetModuleFileNameW(mod, buf, (DWORD)(sizeof(buf) / sizeof(buf[0])));
   return fs::path(buf).parent_path();
}

static void LogAt(unsigned int level, const char* func, int line, const string& msg)
{
   if (g_loggingApi != nullptr)
      g_loggingApi->Log("MediaLoop", func, line, level, msg.c_str());
   std::lock_guard lock(g_logMutex);
   if (g_logPath.empty())
      return;
   SYSTEMTIME t;
   GetLocalTime(&t);
   char stamp[48];
   snprintf(stamp, sizeof(stamp), "%02d:%02d:%02d.%03d %s ", t.wHour, t.wMinute, t.wSecond, t.wMilliseconds,
      level >= LPI_LVL_ERROR ? "ERROR" : level >= LPI_LVL_WARN ? "WARN " : "INFO ");
   std::ofstream f(g_logPath, std::ios::app | std::ios::binary);
   f << stamp << msg << "\r\n";
}

#define LOGI(x) LogAt(LPI_LVL_INFO, __func__, __LINE__, (x))
#define LOGW(x) LogAt(LPI_LVL_WARN, __func__, __LINE__, (x))
#define LOGE(x) LogAt(LPI_LVL_ERROR, __func__, __LINE__, (x))

// ------------------------------------------------------------------------------------------------ ini

using IniSection = std::map<string, string>; // lower case key -> value
using IniFile = std::map<string, IniSection>; // lower case section -> keys

static IniFile ReadIni(const fs::path& path)
{
   IniFile ini;
   std::ifstream f(path, std::ios::binary);
   if (!f)
      return ini;
   std::stringstream ss;
   ss << f.rdbuf();
   string text = ss.str();
   if (text.size() >= 3 && (unsigned char)text[0] == 0xEF && (unsigned char)text[1] == 0xBB && (unsigned char)text[2] == 0xBF)
      text.erase(0, 3);
   string section;
   std::istringstream lines(text);
   string line;
   while (std::getline(lines, line))
   {
      line = Trim(line);
      if (line.empty() || line[0] == ';' || line[0] == '#')
         continue;
      if (line[0] == '[')
      {
         const size_t e = line.find(']');
         section = Lower(Trim(line.substr(1, e == string::npos ? string::npos : e - 1)));
         continue;
      }
      const size_t eq = line.find('=');
      if (eq == string::npos)
         continue;
      string key = Lower(Trim(line.substr(0, eq)));
      string value = line.substr(eq + 1);
      // An inline comment starts with whitespace then ';'
      for (size_t i = 1; i < value.size(); i++)
         if (value[i] == ';' && (value[i - 1] == ' ' || value[i - 1] == '\t'))
         {
            value.resize(i);
            break;
         }
      ini[section][key] = Trim(value);
   }
   return ini;
}

static const string* IniGet(const IniFile& ini, const string& section, const string& key)
{
   const auto s = ini.find(Lower(section));
   if (s == ini.end())
      return nullptr;
   const auto k = s->second.find(Lower(key));
   return k == s->second.end() ? nullptr : &k->second;
}

// ------------------------------------------------------------------------------------------------ plugin state

static const MsgPluginAPI* msgApi = nullptr;
static VPXPluginAPI* vpxApi = nullptr;
static MediaAPI* mediaApi = nullptr;
static uint32_t endpointId = 0;
static unsigned int getVpxApiId = 0, getMediaApiId = 0, onGameStartId = 0, onGameEndId = 0, onGetAuxRendererId = 0, onAuxRendererChgId = 0;
static unsigned int onDisplayChgId = 0, getDisplaySrcId = 0, getSegSrcId = 0;

// Plugin settings (VPinballX.ini [Plugin.MediaLoop]); the table's own .ini overrides them
MSGPI_STRING_VAL_SETTING(scoreViewProp, "ScoreView", "ScoreView media", "Files looped on the ScoreView (DMD / FullDMD) window, '|' separated, relative to the table folder; * and ? allowed. Empty: none", true, "medias\\(ScoreView) *", 1024);
MSGPI_STRING_VAL_SETTING(backglassProp, "Backglass", "Backglass media", "Files looped on the Backglass window, '|' separated, relative to the table folder; * and ? allowed. Empty: none", true, "medias\\(Backglass) *", 1024);
MSGPI_STRING_VAL_SETTING(topperProp, "Topper", "Topper media", "Files looped on the Topper window, '|' separated, relative to the table folder; * and ? allowed. Empty: none", true, "medias\\(Topper) *", 1024);
MSGPI_STRING_VAL_SETTING(dmdProp, "DMD", "DMD position", "Where the live DMD is drawn on the ScoreView media: auto, none, or x,y,w,h in pixels (or %) from the top left", true, "auto", 256);
MSGPI_STRING_VAL_SETTING(fitProp, "Fit", "Fit", "stretch (fill the window) or contain (keep the media's shape)", true, "stretch", 32);
MSGPI_INT_VAL_SETTING(imageSecondsProp, "ImageSeconds", "Picture time", "Seconds a picture shows when the list has more than one file", true, 1, 600, 10);
MSGPI_INT_VAL_SETTING(maxVideoWidthProp, "MaxVideoWidth", "Max video width", "Videos are decoded at most this wide (lower uses less CPU)", true, 320, 3840, 1280);
MSGPI_BOOL_VAL_SETTING(notifyProp, "Notify", "Show what plays", "Show a short notification at game start with the files MediaLoop found", true, false);
MSGPI_BOOL_VAL_SETTING(logFileProp, "LogFile", "Log file", "Also write MediaLoop's log lines to medialoop.log next to the plugin (they always go to vpinball.log)", true, false);
MSGPI_BOOL_VAL_SETTING(dmdBlackProp, "DMDBackground", "Black behind the DMD", "Draw a black box behind the live DMD so the media does not show through its dark dots", true, true);

static const char* const kWindowNames[3] = { "Backglass", "ScoreView", "Topper" };

// The table's own screen for a window, which MediaLoop then leaves alone: a .nix named like the table with a
// ScoreView layout (a VPMU game's LCD, say) for the ScoreView. "" when the table has none for that window. A B2S
// backglass is not one: on the Backglass VPX's priorities decide between it and MediaLoop (B2S 20, MediaLoop 0
// unless a table or VPinballX.ini raises it), so MediaLoop only covers a B2S where the user asked for that.
static string OwnScreen(const fs::path& tablePath, int window)
{
   if (window == 1)
   {
      fs::path nix = tablePath;
      nix.replace_extension(L".nix");
      std::ifstream f(nix, std::ios::binary);
      if (!f)
         return string();
      string line;
      while (std::getline(f, line))
      {
         line = Trim(line);
         if (line.size() > 1 && line[0] == '-' && Lower(Trim(line.substr(1))).rfind("scoreview", 0) == 0)
            return PathUtf8(nix.filename());
      }
   }
   return string();
}

static int WindowIndex(VPXWindowId w)
{
   switch (w)
   {
   case VPXWINDOW_Backglass: return 0;
   case VPXWINDOW_ScoreView: return 1;
   case VPXWINDOW_Topper: return 2;
   default: return -1;
   }
}

static bool IsVideo(const fs::path& p)
{
   static const wchar_t* ext[] = { L".mp4", L".mkv", L".webm", L".avi", L".mov", L".mpg", L".mpeg", L".m4v", L".f4v", L".wmv", L".flv" };
   const std::wstring e = LowerW(p.extension().wstring());
   return std::any_of(std::begin(ext), std::end(ext), [&](const wchar_t* x) { return e == x; });
}

static bool IsImage(const fs::path& p)
{
   static const wchar_t* ext[] = { L".png", L".jpg", L".jpeg", L".bmp", L".gif", L".tga", L".webp", L".exr", L".hdr" };
   const std::wstring e = LowerW(p.extension().wstring());
   return std::any_of(std::begin(ext), std::end(ext), [&](const wchar_t* x) { return e == x; });
}

// Resolve a '|' separated list of files and wildcards into existing media files
static vector<fs::path> ResolveFiles(const string& spec, const fs::path& tableFolder)
{
   vector<fs::path> out;
   for (const string& item : Split(spec, '|'))
   {
      if (item.empty())
         continue;
      fs::path p(Widen(item, CP_UTF8));
      if (p.is_relative())
         p = tableFolder / p;
      const std::wstring name = p.filename().wstring();
      std::error_code ec;
      if (name.find_first_of(L"*?") != std::wstring::npos)
      {
         vector<fs::path> found;
         for (fs::directory_iterator it(p.parent_path(), ec), end; !ec && it != end; it.increment(ec))
            if (it->is_regular_file(ec) && WildMatch(name.c_str(), it->path().filename().c_str()) && (IsVideo(it->path()) || IsImage(it->path())))
               found.push_back(it->path());
         std::sort(found.begin(), found.end(), [](const fs::path& a, const fs::path& b) { return LowerW(a.filename().wstring()) < LowerW(b.filename().wstring()); });
         out.insert(out.end(), found.begin(), found.end());
      }
      else if (fs::is_regular_file(p, ec) && (IsVideo(p) || IsImage(p)))
         out.push_back(p);
      else
         LOGW("  not found or not a picture/video: " + PathUtf8(p));
   }
   return out;
}

// ------------------------------------------------------------------------------------------------ timing

// One file's run time, as written in <Window>.Seconds (a comma separated list, one value per file in play order):
//   7      7 seconds (a shorter video loops, a longer one is cut)      empty or 0  the default (a video plays to its
//   E      a video plays once to its end (a picture: the default)      end, a picture shows ImageSeconds)
//   S      stays until the table ends (a video loops): nothing after it plays
//   R4-10  a random time between 4 and 10 seconds, picked each time the file comes up
//   L3     a video plays 3 times (a picture: 3 x ImageSeconds)
//   O...   once: only in the first round, then skipped ("O", "O5", "OE", "OR3-6", "OL2", "OS")
// Letters in either case; spaces are ignored. A value that cannot be read is the default, and says so (bad).
struct Timing
{
   enum Kind { Default, Seconds, End, Stay, Random, Loop } kind = Default;
   double a = 0.0, b = 0.0; // Seconds: a; Random: a..b
   int n = 0;               // Loop: times
   bool once = false;
   bool bad = false;
   string text;             // as written, for the log
};

static bool ParseNumber(const string& s, double& v)
{
   if (s.empty() || s.find_first_not_of("0123456789.") != string::npos || std::count(s.begin(), s.end(), '.') > 1)
      return false;
   v = atof(s.c_str());
   return true;
}

static Timing ParseTiming(const string& written)
{
   Timing t;
   string s;
   for (char c : written)
      if (c != ' ' && c != '\t')
         s += (char)std::tolower((unsigned char)c);
   t.text = s;
   if (!s.empty() && s[0] == 'o')
   {
      t.once = true;
      s.erase(0, 1);
   }
   double v = 0.0;
   if (s.empty() || s == "0")
      t.kind = Timing::Default;
   else if (s == "e")
      t.kind = Timing::End;
   else if (s == "s")
      t.kind = Timing::Stay;
   else if (s[0] == 'r')
   {
      const size_t dash = s.find('-');
      double lo = 0.0, hi = 0.0;
      if (dash != string::npos && ParseNumber(s.substr(1, dash - 1), lo) && ParseNumber(s.substr(dash + 1), hi) && lo > 0.0 && hi >= lo)
      {
         t.kind = Timing::Random;
         t.a = lo;
         t.b = hi;
      }
      else
         t.bad = true;
   }
   else if (s[0] == 'l')
   {
      double times = 0.0;
      if (ParseNumber(s.substr(1), times) && times >= 1.0 && times == (double)(int)times)
      {
         t.kind = Timing::Loop;
         t.n = (int)times;
      }
      else
         t.bad = true;
   }
   else if (ParseNumber(s, v) && v > 0.0)
   {
      t.kind = Timing::Seconds;
      t.a = v;
   }
   else
      t.bad = true;
   if (t.bad)
      t.kind = Timing::Default;
   return t;
}

// One Timing per file: the list's values in order; more values than files are ignored, fewer: the default
static vector<Timing> ParseTimings(const string& list, size_t files)
{
   vector<Timing> out(files);
   size_t i = 0, start = 0;
   while (i < files && start <= list.size())
   {
      const size_t comma = list.find(',', start);
      out[i++] = ParseTiming(list.substr(start, comma == string::npos ? string::npos : comma - start));
      if (comma == string::npos)
         break;
      start = comma + 1;
   }
   return out;
}

// The files of one round, as indexes: round 0 plays every file, later rounds leave out the "once" ones. In file
// order, or shuffled (the once files first, in their order, then the others in a new random order each round).
static vector<size_t> RoundOrder(const vector<Timing>& t, int round, bool shuffle, std::mt19937& rng)
{
   vector<size_t> once, rest;
   for (size_t i = 0; i < t.size(); i++)
      (t[i].once ? once : rest).push_back(i);
   if (shuffle)
      std::shuffle(rest.begin(), rest.end(), rng);
   if (round > 0)
      return rest;
   if (shuffle)
   {
      once.insert(once.end(), rest.begin(), rest.end());
      return once;
   }
   vector<size_t> all(t.size());
   for (size_t i = 0; i < all.size(); i++)
      all[i] = i;
   return all;
}

// How long a picture shows: seconds, or a negative number for "until the table ends"
static double PictureSeconds(const Timing& t, int imageSeconds, std::mt19937& rng)
{
   switch (t.kind)
   {
   case Timing::Seconds: return t.a;
   case Timing::Random: return std::uniform_real_distribution<double>(t.a, t.b)(rng);
   case Timing::Loop: return (double)t.n * imageSeconds;
   case Timing::Stay: return -1.0;
   default: return (double)imageSeconds;
   }
}

// ------------------------------------------------------------------------------------------------ player

// Plays a list of media files on one window, in a worker thread. Videos are decoded through VPX's
// media service (MediaPlugin) on the worker thread, which copies each due frame into a buffer that the
// render thread uploads to a texture. Pictures are loaded into a texture (CreateTexture is thread safe).
// Textures are only made current, kept for a crossfade and deleted on the render thread.
struct Options
{
   vector<Timing> timings; // one per file
   int imageSeconds = 10;
   bool shuffle = false;
   double fade = 0.0;      // seconds of crossfade between two files; 0: a cut
};

class Player
{
public:
   explicit Player(string label, vector<fs::path> files, Options opt, unsigned int maxW, unsigned int maxH)
      : m_label(std::move(label)), m_files(std::move(files)), m_opt(std::move(opt)), m_maxW(maxW), m_maxH(maxH), m_rng(std::random_device {}())
   {
      m_opt.timings.resize(m_files.size());
      m_running = true;
      m_thread = std::thread(&Player::Run, this);
   }

   ~Player()
   {
      {
         std::lock_guard lock(m_mutex);
         m_running = false;
      }
      m_cv.notify_all();
      if (m_thread.joinable())
         m_thread.join();
      for (VPXTexture t : { m_videoTex, m_imageTex, m_pendingImage, m_fadeTex })
         if (t)
            vpxApi->DeleteTexture(t);
   }

   // Render thread: the texture to draw, or nullptr when nothing is ready yet
   VPXTexture Current()
   {
      std::lock_guard lock(m_mutex);
      const bool newItem = m_itemSerial != m_shownSerial && (m_pendingImage != nullptr || m_newPixels);
      if (newItem)
      {
         // the previous file's last picture (what was drawn last, video or picture) stays on top, fading out,
         // while the new one starts under it
         VPXTexture leaving = m_lastShown;
         if (m_fadeTex)
            vpxApi->DeleteTexture(m_fadeTex);
         m_fadeTex = nullptr;
         if (m_opt.fade > 0.0 && leaving)
         {
            m_fadeTex = leaving;
            m_fadeAspect = m_shownAspect;
            m_fadeStart = std::chrono::steady_clock::now();
            if (leaving == m_videoTex)
               m_videoTex = nullptr; // the new file gets a texture of its own
            if (leaving == m_imageTex)
               m_imageTex = nullptr;
         }
         m_lastShown = nullptr;
         m_shownSerial = m_itemSerial;
      }
      if (m_pendingImage)
      {
         if (m_imageTex)
            vpxApi->DeleteTexture(m_imageTex);
         m_imageTex = m_pendingImage;
         m_pendingImage = nullptr;
         if (const VPXTextureInfo* info = vpxApi->GetTextureInfo(m_imageTex); info && info->height)
            m_imageAspect = (float)info->width / (float)info->height;
      }
      if (m_showImage)
      {
         m_shownAspect = m_imageAspect;
         m_lastShown = m_imageTex;
         return m_imageTex;
      }
      if (m_newPixels)
      {
         vpxApi->UpdateTexture(&m_videoTex, (int)m_pixW, (int)m_pixH, VPXTEXFMT_sRGBA8, m_pixels.data());
         m_newPixels = false;
      }
      m_shownAspect = m_videoAspect;
      m_lastShown = m_haveVideoFrame ? m_videoTex : nullptr;
      return m_lastShown;
   }

   float AspectRatio()
   {
      std::lock_guard lock(m_mutex);
      return m_shownAspect;
   }

   // Render thread: the leaving file's picture and how opaque it still is (0: no fade going on)
   VPXTexture Fading(float& alpha, float& aspect)
   {
      std::lock_guard lock(m_mutex);
      alpha = 0.f;
      if (m_fadeTex == nullptr)
         return nullptr;
      const double t = std::chrono::duration<double>(std::chrono::steady_clock::now() - m_fadeStart).count() / std::max(0.01, m_opt.fade);
      if (t >= 1.0)
      {
         vpxApi->DeleteTexture(m_fadeTex);
         m_fadeTex = nullptr;
         return nullptr;
      }
      alpha = (float)(1.0 - t);
      aspect = m_fadeAspect;
      return m_fadeTex;
   }

private:
   bool Wait(double seconds) // false when stopping; a negative time waits until the table ends
   {
      std::unique_lock lock(m_mutex);
      if (seconds < 0.0)
         m_cv.wait(lock, [this] { return !m_running; });
      else
         m_cv.wait_for(lock, std::chrono::duration<double>(seconds), [this] { return !m_running; });
      return m_running;
   }

   bool Running()
   {
      std::lock_guard lock(m_mutex);
      return m_running;
   }

   void NextItem()
   {
      std::lock_guard lock(m_mutex);
      m_itemSerial++;
   }

   bool ShowImage(const fs::path& path)
   {
      std::ifstream f(path, std::ios::binary | std::ios::ate);
      if (!f)
      {
         LOGE(m_label + " | cannot read picture " + PathUtf8(path));
         return false;
      }
      const std::streamsize size = f.tellg();
      f.seekg(0);
      vector<uint8_t> data((size_t)size);
      f.read(reinterpret_cast<char*>(data.data()), size);
      VPXTexture tex = vpxApi->CreateTexture(data.data(), (int)size);
      if (tex == nullptr)
      {
         LOGE(m_label + " | cannot decode picture " + PathUtf8(path.filename()));
         return false;
      }
      std::lock_guard lock(m_mutex);
      if (m_pendingImage) // not taken by the render thread yet: replaced
         vpxApi->DeleteTexture(m_pendingImage);
      m_pendingImage = tex;
      m_showImage = true;
      return true;
   }

   // Plays one video: `loops` times (-1: until stopped), or for `limit` seconds when that is >= 0 (looping a shorter
   // video, cutting a longer one). Returns false when stopping.
   bool PlayVideo(const fs::path& path, int loops, double limit)
   {
      if (mediaApi == nullptr)
      {
         LOGE("VPX media service not available: videos cannot play (VPX 10.9 build 7447 or newer is needed)");
         return Wait(3600.0);
      }
      Media media = mediaApi->Open(PathUtf8(path).c_str(), MEDIA_OPEN_DEFAULT);
      if (media == nullptr)
      {
         LOGE(m_label + " | cannot open video " + PathUtf8(path));
         return Wait(5.0);
      }
      MediaInfo info {};
      mediaApi->GetInfo(media, &info);
      if (info.videoWidth == 0 || info.videoHeight == 0)
      {
         LOGE(m_label + " | no video stream in " + PathUtf8(path.filename()));
         mediaApi->Close(media);
         return Wait(5.0);
      }
      unsigned int w = info.videoWidth, h = info.videoHeight;
      const double scale = std::min({ 1.0, (double)m_maxW / w, (double)m_maxH / h });
      if (scale < 1.0)
      {
         w = std::max(2u, (unsigned int)(w * scale) & ~1u);
         h = std::max(2u, (unsigned int)(h * scale) & ~1u);
         mediaApi->SetVideoFrameSize(media, w, h);
      }
      const float aspect = (float)info.videoWidth / (float)info.videoHeight;

      using clock = std::chrono::steady_clock;
      const clock::time_point itemStart = clock::now();
      bool haveStart = false;
      clock::time_point wallStart;
      double ptsStart = 0.0;
      int played = 0;
      bool ok = true;
      bool first = true;
      while (true)
      {
         if (!Running())
         {
            ok = false;
            break;
         }
         if (limit >= 0.0 && std::chrono::duration<double>(clock::now() - itemStart).count() >= limit)
            break;
         MediaOutput out {};
         if (mediaApi->Read(media, &out) < 0 || out.type == MEDIA_OUT_ERROR)
         {
            LOGE(m_label + " | error while decoding " + PathUtf8(path.filename()));
            ok = Wait(2.0);
            break;
         }
         if (out.type == MEDIA_OUT_EOF)
         {
            played++;
            const bool again = limit >= 0.0 ? true : (loops < 0 || played < loops);
            if (!again)
               break;
            if (mediaApi->Seek(media, 0.0) < 0)
            {
               LOGE(m_label + " | cannot loop " + PathUtf8(path.filename()));
               ok = limit >= 0.0 ? Wait(std::max(0.0, limit - std::chrono::duration<double>(clock::now() - itemStart).count())) : Wait(-1.0);
               break;
            }
            haveStart = false;
            continue;
         }
         if (out.type != MEDIA_OUT_VIDEO)
            continue; // audio is not played: the videos are muted
         if (!haveStart)
         {
            haveStart = true;
            wallStart = clock::now();
            ptsStart = out.pts;
         }
         const double due = out.pts - ptsStart;
         const double now = std::chrono::duration<double>(clock::now() - wallStart).count();
         if (due > now && !Wait(due - now))
         {
            mediaApi->ReleaseFrame(media, out.videoFrame);
            ok = false;
            break;
         }
         if (now - due > 0.1 && !first)
         {
            mediaApi->ReleaseFrame(media, out.videoFrame); // late: skip to catch up
            continue;
         }
         const uint8_t* px = nullptr;
         unsigned int fw = 0, fh = 0;
         if (mediaApi->GetFramePixels(media, out.videoFrame, &px, &fw, &fh) == 0 && px != nullptr && fw > 0 && fh > 0)
         {
            std::lock_guard lock(m_mutex);
            m_pixels.assign(px, px + (size_t)fw * fh * 4);
            m_pixW = fw;
            m_pixH = fh;
            m_newPixels = true;
            m_haveVideoFrame = true;
            m_showImage = false;
            m_videoAspect = aspect;
            first = false;
         }
         mediaApi->ReleaseFrame(media, out.videoFrame);
      }
      mediaApi->Close(media);
      return ok;
   }

   static string Describe(const Timing& t)
   {
      string s = t.once ? "once, " : "";
      switch (t.kind)
      {
      case Timing::Seconds: return s + std::to_string(t.a).substr(0, std::to_string(t.a).find('.') + 2) + " s";
      case Timing::End: return s + "to its end";
      case Timing::Stay: return s + "until the table ends";
      case Timing::Random: return s + "random " + std::to_string((int)t.a) + "-" + std::to_string((int)t.b) + " s";
      case Timing::Loop: return s + std::to_string(t.n) + " times";
      default: return s + "default";
      }
   }

   void Run()
   {
      for (size_t i = 0; i < m_files.size(); i++)
      {
         const Timing& t = m_opt.timings[i];
         LOGI(m_label + " | " + std::to_string(i + 1) + ". " + PathUtf8(m_files[i].filename()) + ": " + Describe(t)
            + (t.bad ? " ('" + t.text + "' could not be read: the default is used)" : ""));
         if (t.kind == Timing::Stay && i + 1 < m_files.size())
            LOGW(m_label + " | " + PathUtf8(m_files[i].filename()) + " stays until the table ends: the files after it never play");
      }
      const bool single = m_files.size() == 1;
      for (int round = 0; Running(); round++)
      {
         const vector<size_t> order = RoundOrder(m_opt.timings, round, m_opt.shuffle, m_rng);
         if (order.empty())
         {
            Wait(-1.0); // only "once" files, all played: the last one stays
            return;
         }
         for (size_t k : order)
         {
            if (!Running())
               return;
            const fs::path& file = m_files[k];
            const Timing& t = m_opt.timings[k];
            NextItem();
            const bool stay = single || t.kind == Timing::Stay;
            if (IsVideo(file))
            {
               int loops = 1;
               double limit = -1.0;
               if (stay)
                  loops = -1;
               else if (t.kind == Timing::Seconds)
                  limit = t.a;
               else if (t.kind == Timing::Random)
                  limit = std::uniform_real_distribution<double>(t.a, t.b)(m_rng);
               else if (t.kind == Timing::Loop)
                  loops = t.n;
               LOGI(m_label + " | playing " + PathUtf8(file.filename()) + (limit >= 0.0 ? " for " + std::to_string((int)(limit + 0.5)) + " s" : loops < 0 ? " (loops)" : loops > 1 ? " " + std::to_string(loops) + " times" : ""));
               if (!PlayVideo(file, loops, limit))
                  return;
            }
            else
            {
               const double seconds = stay ? -1.0 : PictureSeconds(t, m_opt.imageSeconds, m_rng);
               LOGI(m_label + " | showing picture " + PathUtf8(file.filename()) + (seconds >= 0.0 ? " for " + std::to_string((int)(seconds + 0.5)) + " s" : ""));
               if (!ShowImage(file))
               {
                  if (!Wait(stay ? -1.0 : 2.0))
                     return;
                  continue;
               }
               if (!Wait(seconds))
                  return;
            }
            if (stay)
            {
               Wait(-1.0);
               return;
            }
         }
      }
   }

   const string m_label; // "<Window> | <table>"
   const vector<fs::path> m_files;
   Options m_opt;
   const unsigned int m_maxW, m_maxH;
   std::mt19937 m_rng;
   std::thread m_thread;
   std::mutex m_mutex;
   std::condition_variable m_cv;
   bool m_running = false;
   // Shared with the render thread (under m_mutex)
   vector<uint8_t> m_pixels;
   unsigned int m_pixW = 0, m_pixH = 0;
   bool m_newPixels = false;
   bool m_haveVideoFrame = false;
   bool m_showImage = false;
   VPXTexture m_pendingImage = nullptr; // made by the worker, taken over by the render thread
   float m_videoAspect = 16.f / 9.f;
   uint64_t m_itemSerial = 0, m_shownSerial = 0;
   // Render thread only (touched under m_mutex, in Current / Fading)
   float m_imageAspect = 16.f / 9.f, m_shownAspect = 16.f / 9.f, m_fadeAspect = 16.f / 9.f;
   VPXTexture m_videoTex = nullptr;
   VPXTexture m_imageTex = nullptr;
   VPXTexture m_fadeTex = nullptr;
   VPXTexture m_lastShown = nullptr; // one of the above (not owned): what was drawn last
   std::chrono::steady_clock::time_point m_fadeStart;
};

// ------------------------------------------------------------------------------------------------ per game

struct WindowSetup
{
   vector<fs::path> files;
   Options opt;
   string fit = "stretch";
   std::unique_ptr<Player> player;
   bool started = false;
   uint64_t framesDrawn = 0;
};

struct DmdRect
{
   bool none = false;
   bool automatic = true;
   float v[4] = {};
   bool pct[4] = {};
};

static WindowSetup g_windows[3];
static DmdRect g_dmdRect;
static bool g_enabled = false;
static string g_tableName;
static bool g_flipY = false;
static int g_imageSeconds = 10;
static unsigned int g_maxVideoWidth = 1280;
static bool g_dmdBlack = true;

// Live DMD source (the default display, as Nixie picks it)
static bool g_displaysDirty = true;
static vector<DisplaySrcId> g_displays;
static const DisplaySrcId* g_display = nullptr;
static unsigned int g_segCount = 0;
static VPXTexture g_dmdTex = nullptr;
static unsigned int g_dmdFrameId = 0;
static bool g_dmdUploaded = false;
static VPXTexture g_blackTex = nullptr;
static bool g_unknownFormatLogged = false;

static DmdRect ParseDmdRect(const string& value)
{
   DmdRect r;
   const string v = Lower(Trim(value));
   if (v.empty() || v == "auto")
      return r;
   if (v == "none" || v == "off" || v == "0")
   {
      r.none = true;
      r.automatic = false;
      return r;
   }
   const vector<string> parts = Split(v, ',');
   if (parts.size() != 4)
   {
      LOGW("DMD position '" + value + "' is not x,y,w,h: using auto");
      return r;
   }
   for (int i = 0; i < 4; i++)
   {
      string p = parts[i];
      r.pct[i] = !p.empty() && p.back() == '%';
      if (r.pct[i])
         p.pop_back();
      r.v[i] = (float)atof(p.c_str());
   }
   r.automatic = false;
   return r;
}

static void RefreshDisplays()
{
   g_displaysDirty = false;
   g_display = nullptr;
   g_displays.clear();
   GetDisplaySrcMsg msg { 0, 0, nullptr };
   msgApi->BroadcastMsg(endpointId, getDisplaySrcId, &msg);
   if (msg.count > 0)
   {
      g_displays.resize(msg.count);
      msg = { (unsigned int)g_displays.size(), 0, g_displays.data() };
      msgApi->BroadcastMsg(endpointId, getDisplaySrcId, &msg);
      g_displays.resize(std::min<size_t>(msg.count, g_displays.size()));
   }
   // A video screen beside the DMD (Ghostbusters' Ecto-Goggles, which PinMAME marks as CRT) is larger than the DMD:
   // take it only when the game has nothing else, as VPX's PinMAME plugin does
   const auto isScreen = [](const DisplaySrcId& s) {
      const unsigned int family = s.hardware & CTLPI_DISPLAY_HARDWARE_FAMILY_MASK;
      return family == CTLPI_DISPLAY_HARDWARE_CRT_DISPLAY || family == CTLPI_DISPLAY_HARDWARE_LCD_DISPLAY;
   };
   const bool hasDmd = std::any_of(g_displays.begin(), g_displays.end(), [&](const DisplaySrcId& s) { return !isScreen(s); });
   // Default display: the largest, then color over monochrome, then RGB888, then the first of an endpoint
   unsigned int bestSize = 0;
   for (const DisplaySrcId& s : g_displays)
   {
      if (hasDmd && isScreen(s))
         continue;
      const unsigned int size = s.width * s.height;
      if (g_display == nullptr || bestSize < size
         || (bestSize == size && g_display->frameFormat != s.frameFormat && g_display->frameFormat == CTLPI_DISPLAY_FORMAT_LUM32F)
         || (bestSize == size && g_display->frameFormat != s.frameFormat && s.frameFormat == CTLPI_DISPLAY_FORMAT_SRGB888)
         || (bestSize == size && g_display->frameFormat == s.frameFormat && g_display->id.resId > s.id.resId))
      {
         g_display = &s;
         bestSize = size;
      }
   }
   // Follow the override chain (colorization, upscaling) to its tail
   for (size_t guard = 0; g_display != nullptr && guard < g_displays.size(); guard++)
   {
      const DisplaySrcId* next = nullptr;
      for (const DisplaySrcId& s : g_displays)
         if (s.overrideId.id == g_display->id.id && s.id.id != g_display->id.id)
            next = &s;
      if (next == nullptr)
         break;
      g_display = next;
   }
   GetSegSrcMsg seg { 0, 0, nullptr };
   msgApi->BroadcastMsg(endpointId, getSegSrcId, &seg);
   g_segCount = seg.count;
   g_dmdUploaded = false;
   if (g_display)
      LOGI("live display: " + std::to_string(g_display->width) + "x" + std::to_string(g_display->height) + " (" + std::to_string(g_displays.size()) + " display source(s), "
         + std::to_string(g_segCount) + " segment display(s))");
   else
      LOGI("no live DMD (" + std::to_string(g_segCount) + " segment display(s))");
}

static void OnDisplaysChanged(const unsigned int, void*, void*) { g_displaysDirty = true; }

static void StopAll()
{
   for (int i = 0; i < 3; i++)
   {
      const WindowSetup& w = g_windows[i];
      if (g_enabled && !w.files.empty())
         LOGI(string(kWindowNames[i]) + " | " + g_tableName + " | "
            + (w.framesDrawn ? "shown by MediaLoop (" + std::to_string(w.framesDrawn) + " frames drawn)"
               : w.started  ? "started, but nothing was drawn (the media did not decode)"
                            : "not used: another renderer (higher Priority) drew this window"));
   }
   for (WindowSetup& w : g_windows)
   {
      w.player.reset();
      w.files.clear();
      w.opt = Options {};
      w.started = false;
      w.framesDrawn = 0;
   }
   if (g_dmdTex)
   {
      vpxApi->DeleteTexture(g_dmdTex);
      g_dmdTex = nullptr;
   }
   if (g_blackTex)
   {
      vpxApi->DeleteTexture(g_blackTex);
      g_blackTex = nullptr;
   }
   g_dmdUploaded = false;
   g_displays.clear();
   g_display = nullptr;
   g_displaysDirty = true;
   g_enabled = false;
}

static void OnGameStart(const unsigned int, void*, void*)
{
   StopAll();
   VPXTableInfo tableInfo {};
   vpxApi->GetTableInfo(&tableInfo);
   const fs::path tablePath = PathFromNative(tableInfo.path);
   if (tablePath.empty())
      return;
   const fs::path tableFolder = tablePath.parent_path();
   g_tableName = PathUtf8(tablePath.stem());
   fs::path iniPath = tablePath;
   iniPath.replace_extension(L".ini");
   const IniFile ini = ReadIni(iniPath);
   const string sec = "Plugin.MediaLoop";
   LOGI("---- " + PathUtf8(tablePath.filename()) + (ini.empty() ? " (no table .ini)" : ""));

   if (const string* en = IniGet(ini, sec, "Enable"); en && (*en == "0" || Lower(*en) == "false"))
   {
      LOGI("switched off for this table (Enable = 0)");
      return;
   }
   g_enabled = true;
   g_flipY = [&] { const string* f = IniGet(ini, sec, "FlipY"); return f && *f == "1"; }();
   g_imageSeconds = imageSecondsProp_Val > 0 ? imageSecondsProp_Val : 10;
   if (const string* s = IniGet(ini, sec, "ImageSeconds"))
      g_imageSeconds = std::max(1, atoi(s->c_str()));
   g_maxVideoWidth = (unsigned int)std::max(320, maxVideoWidthProp_Val);
   g_dmdBlack = dmdBlackProp_Val != 0;
   if (const string* s = IniGet(ini, sec, "DMDBackground"))
      g_dmdBlack = *s != "0";

   const char* globals[3] = { backglassProp_Val, scoreViewProp_Val, topperProp_Val };
   string summary;
   for (int i = 0; i < 3; i++)
   {
      const string* own = IniGet(ini, sec, kWindowNames[i]);
      // a table that brings its own screen for this window keeps it, unless its .ini names MediaLoop's files there
      if (!own)
      {
         if (const string mine = OwnScreen(tablePath, i); !mine.empty())
         {
            LOGI(string(kWindowNames[i]) + ": left to the table's own " + mine + " (name files under " + kWindowNames[i]
               + " in the table's .ini to play them there anyway)");
            continue;
         }
      }
      const string spec = own ? *own : string(globals[i]);
      // a key for this window (ScoreView.Fit), else for every window (Fit)
      auto windowKey = [&](const string& key) {
         const string* v = IniGet(ini, sec, string(kWindowNames[i]) + "." + key);
         return v ? v : IniGet(ini, sec, key);
      };
      const string fit = [&] {
         const string* f = windowKey("Fit");
         return Lower(f ? *f : string(fitProp_Val));
      }();
      g_windows[i].fit = fit;
      if (Lower(spec) == "none" || Lower(spec) == "off" || spec.empty())
      {
         LOGI(string(kWindowNames[i]) + ": none" + (own ? " (table .ini)" : ""));
         continue;
      }
      g_windows[i].files = ResolveFiles(spec, tableFolder);
      Options& opt = g_windows[i].opt;
      opt.imageSeconds = g_imageSeconds;
      const string* seconds = windowKey("Seconds");
      opt.timings = ParseTimings(seconds ? *seconds : string(), g_windows[i].files.size());
      const string* order = windowKey("Order");
      opt.shuffle = order && Lower(Trim(*order)) == "shuffle";
      if (const string* fade = windowKey("Fade"))
         opt.fade = std::clamp(atof(fade->c_str()), 0.0, 10.0);
      LOGI(string(kWindowNames[i]) + ": '" + spec + "'" + (own ? " (table .ini)" : "") + " -> " + std::to_string(g_windows[i].files.size()) + " file(s)"
         + (seconds ? ", Seconds = " + *seconds : "") + (opt.shuffle ? ", shuffled" : "") + (opt.fade > 0.0 ? ", fade " + std::to_string(opt.fade).substr(0, 4) + " s" : ""));
      for (const fs::path& f : g_windows[i].files)
         LOGI("  " + PathUtf8(f));
      if (!g_windows[i].files.empty())
         summary += string(summary.empty() ? "" : ", ") + kWindowNames[i] + " " + PathUtf8(g_windows[i].files.front().filename())
            + (g_windows[i].files.size() > 1 ? " +" + std::to_string(g_windows[i].files.size() - 1) : "");
   }
   const string* dmdOwn = IniGet(ini, sec, "ScoreView.DMD");
   if (!dmdOwn)
      dmdOwn = IniGet(ini, sec, "DMD");
   g_dmdRect = ParseDmdRect(dmdOwn ? *dmdOwn : string(dmdProp_Val));
   LOGI(string("DMD position: ") + (dmdOwn ? *dmdOwn + " (table .ini)" : string(dmdProp_Val)));
   bool notify = notifyProp_Val != 0;
   if (const string* s = IniGet(ini, sec, "Notify"))
      notify = *s == "1" || Lower(*s) == "true";
   if (notify && !summary.empty())
      vpxApi->PushNotification(("MediaLoop: " + summary).c_str(), 6000);
}

static void OnGameEnd(const unsigned int, void*, void*) { StopAll(); }

static void DrawTex(VPXRenderContext2D* ctx, VPXTexture tex, float x, float y, float w, float h, float alpha = 1.f)
{
   const VPXTextureInfo* info = vpxApi->GetTextureInfo(tex);
   if (info == nullptr || info->width == 0 || info->height == 0)
      return;
   const float th = (float)info->height;
   if (g_flipY)
      ctx->DrawImage(ctx, tex, 1.f, 1.f, 1.f, alpha, 0.f, th, (float)info->width, -th, 0.f, 0.f, 0.f, x, y, w, h);
   else
      ctx->DrawImage(ctx, tex, 1.f, 1.f, 1.f, alpha, 0.f, 0.f, (float)info->width, th, 0.f, 0.f, 0.f, x, y, w, h);
}

// Draws the live DMD on the ScoreView media. ScoreView.DMD is measured from the top left. VPX's DrawImage takes
// top-down coordinates (as for the media), DrawDisplay bottom-up ones, so the black box and the DMD get different y.
static void DrawDmd(VPXRenderContext2D* ctx, float W, float H)
{
   if (g_dmdRect.none || g_display == nullptr)
      return;
   const DisplayFrame frame = g_display->GetRenderFrame(g_display->callContext);
   if (frame.frame == nullptr)
      return;
   if (!g_dmdUploaded || frame.frameId != g_dmdFrameId || g_dmdTex == nullptr)
   {
      // 4 = CTLPI_DISPLAY_FORMAT_SBGRA8888 / VPXTEXFMT_sBGRA8, added in 10.9 RC2 (build 7468); never sent by older builds
      const VPXTextureFormat fmt = g_display->frameFormat == CTLPI_DISPLAY_FORMAT_LUM32F ? VPXTEXFMT_BW32F
         : g_display->frameFormat == CTLPI_DISPLAY_FORMAT_SRGB565                        ? VPXTEXFMT_sRGB565
         : g_display->frameFormat == CTLPI_DISPLAY_FORMAT_SBGRA8888                      ? VPXTEXFMT_sBGRA8
                                                                                         : VPXTEXFMT_sRGB8;
      if (g_display->frameFormat > CTLPI_DISPLAY_FORMAT_SBGRA8888)
      {
         if (!g_unknownFormatLogged)
            LOGW("live display uses frame format " + std::to_string(g_display->frameFormat) + ", unknown to this build: the DMD is not drawn");
         g_unknownFormatLogged = true;
         return;
      }
      vpxApi->UpdateTexture(&g_dmdTex, (int)g_display->width, (int)g_display->height, fmt, frame.frame);
      g_dmdFrameId = frame.frameId;
      g_dmdUploaded = true;
   }
   float x, y, w, h; // top left origin, output pixels
   if (g_dmdRect.automatic)
   {
      w = W * 0.8f;
      h = w * (float)g_display->height / (float)std::max(1u, g_display->width);
      if (h > H * 0.8f)
      {
         h = H * 0.8f;
         w = h * (float)g_display->width / (float)std::max(1u, g_display->height);
      }
      x = (W - w) * 0.5f;
      y = (H - h) * 0.5f;
   }
   else
   {
      const float dims[4] = { W, H, W, H };
      float v[4];
      for (int i = 0; i < 4; i++)
         v[i] = g_dmdRect.pct[i] ? g_dmdRect.v[i] * dims[i] / 100.f : g_dmdRect.v[i];
      x = v[0];
      y = v[1];
      w = v[2];
      h = v[3];
   }
   const float ry = H - y - h; // bottom up, for DrawDisplay
   if (g_dmdBlack)
   {
      if (g_blackTex == nullptr)
      {
         const uint8_t black[4] = { 0, 0, 0, 255 };
         vpxApi->UpdateTexture(&g_blackTex, 1, 1, VPXTEXFMT_sRGBA8, black);
      }
      if (g_blackTex)
         ctx->DrawImage(ctx, g_blackTex, 1.f, 1.f, 1.f, 1.f, 0.f, 0.f, 1.f, 1.f, 0.f, 0.f, 0.f, x, y, w, h); // top down, as DrawTex
   }
   const unsigned int family = g_display->hardware & CTLPI_DISPLAY_HARDWARE_FAMILY_MASK;
   const VPXDisplayRenderStyle style = family == CTLPI_DISPLAY_HARDWARE_RGB_LED ? VPXDMDStyle_Colorized
      : (family == CTLPI_DISPLAY_HARDWARE_CRT_DISPLAY || family == CTLPI_DISPLAY_HARDWARE_LCD_DISPLAY) ? VPXDMDStyle_Smoothed
                                                                                                       : VPXDMDStyle_Plasma;
   ctx->DrawDisplay(ctx, style, nullptr, 1.f, 1.f, 1.f, 0.f, 0.f, 0.f, 1.f, 1.f, 1.f, 1.f, 1.f, g_dmdTex, 1.f, 1.f, 1.f, 1.f, 1.f, 0.f, 0.f, 0.f, 0.f, x, ry, w, h);
}

static int MSGPIAPI OnRender(VPXRenderContext2D* ctx, void*)
{
   if (!g_enabled || vpxApi == nullptr)
      return 0;
   const int i = WindowIndex(ctx->window);
   if (i < 0)
      return 0;
   WindowSetup& win = g_windows[i];
   if (win.files.empty())
      return 0;
   const float W = ctx->outWidth > 0.f ? ctx->outWidth : ctx->srcWidth;
   const float H = ctx->outHeight > 0.f ? ctx->outHeight : ctx->srcHeight;
   if (W <= 0.f || H <= 0.f)
      return 0;

   if (i == 1)
   {
      if (g_displaysDirty)
         RefreshDisplays();
      // A table with segment displays and no DMD: leave the ScoreView to Nixie, which draws the segments
      if (g_display == nullptr && g_segCount > 0 && !g_dmdRect.none)
         return 0;
   }

   if (!win.started)
   {
      win.started = true;
      const unsigned int maxW = std::min(g_maxVideoWidth, (unsigned int)W);
      const unsigned int maxH = (unsigned int)std::max(2.f, H * (float)maxW / W);
      LOGI(string(kWindowNames[i]) + " window " + std::to_string((int)W) + "x" + std::to_string((int)H) + ": starting");
      win.player = std::make_unique<Player>(string(kWindowNames[i]) + " | " + g_tableName, win.files, win.opt, maxW, maxH);
   }
   VPXTexture tex = win.player->Current();
   if (tex == nullptr)
      return 0; // nothing decoded yet: let the next renderer show this frame

   ctx->srcWidth = W;
   ctx->srcHeight = H;
   auto place = [&](float ar, float& x, float& y, float& w, float& h) {
      x = 0.f, y = 0.f, w = W, h = H;
      if (win.fit != "contain" || ar <= 0.f)
         return;
      if (W / H > ar)
      {
         w = H * ar;
         x = (W - w) * 0.5f;
      }
      else
      {
         h = W / ar;
         y = (H - h) * 0.5f;
      }
   };
   float x, y, w, h;
   place(win.player->AspectRatio(), x, y, w, h);
   DrawTex(ctx, tex, x, y, w, h);
   float fadeAlpha = 0.f, fadeAspect = 0.f;
   if (VPXTexture leaving = win.player->Fading(fadeAlpha, fadeAspect); leaving != nullptr && fadeAlpha > 0.f)
   {
      float fx, fy, fw, fh;
      place(fadeAspect, fx, fy, fw, fh);
      DrawTex(ctx, leaving, fx, fy, fw, fh, fadeAlpha); // the file before, fading out over the new one
   }
   if (i == 1)
      DrawDmd(ctx, W, H);
   if (win.framesDrawn++ == 0)
      LOGI(string(kWindowNames[i]) + " | " + g_tableName + " | MediaLoop is now drawing this window" + (i == 1 && !g_dmdRect.none && g_display == nullptr ? " (no live DMD to draw on it)" : ""));
   return 1;
}

static void OnGetRenderer(const unsigned int, void*, void* msgData)
{
   static AncillaryRendererDef entry = { "MediaLoop", "MediaLoop", "Loops the table's media (medias folder) with the live DMD on top", nullptr, OnRender };
   GetAncillaryRendererMsg* msg = static_cast<GetAncillaryRendererMsg*>(msgData);
   if (msg->window == VPXWINDOW_Backglass || msg->window == VPXWINDOW_ScoreView || msg->window == VPXWINDOW_Topper)
   {
      if (msg->count < msg->maxEntryCount)
         msg->entries[msg->count] = entry;
      msg->count++;
   }
}

} // namespace MediaLoop

using namespace MediaLoop;

ML_EXPORT void MediaLoopPluginLoad(const uint32_t sessionId, const MsgPluginAPI* api)
{
   msgApi = api;
   endpointId = sessionId;
   {
      const unsigned int getLoggingApiId = msgApi->GetMsgID(LOGPI_NAMESPACE, LOGPI_MSG_GET_API);
      msgApi->BroadcastMsg(endpointId, getLoggingApiId, &g_loggingApi);
      msgApi->ReleaseMsgID(getLoggingApiId);
      if (g_loggingApi != nullptr && g_loggingApi->version != 1)
         g_loggingApi = nullptr;
   }
   msgApi->RegisterSetting(endpointId, &logFileProp);
   if (logFileProp_Val)
   {
      std::lock_guard lock(g_logMutex);
      g_logPath = PluginFolder() / L"medialoop.log";
      // VPX unloads and loads the plugins again when it goes back to its menu after a table, so the file is
      // kept across loads; it starts over only once it grows past 512 KB
      std::error_code ec;
      if (fs::file_size(g_logPath, ec) > 512 * 1024 && !ec)
         std::ofstream(g_logPath, std::ios::trunc | std::ios::binary);
   }
   LOGI("======== VPX MediaLoop " MEDIALOOP_VERSION " loaded");

   msgApi->BroadcastMsg(endpointId, getVpxApiId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_MSG_GET_API), &vpxApi);
   msgApi->BroadcastMsg(endpointId, getMediaApiId = msgApi->GetMsgID(MEDIAPI_NAMESPACE, MEDIAPI_MSG_GET_API), &mediaApi);
   if (vpxApi == nullptr)
      LOGE("VPX API not found: this VPX build is not supported");
   if (mediaApi == nullptr)
      LOGE("VPX media service not found: pictures work, videos do not (needs VPX 10.9 build 7447 or newer)");
   else if (mediaApi->version != 1)
   {
      LOGE("VPX media service version " + std::to_string(mediaApi->version) + " is not supported: videos are off");
      mediaApi = nullptr;
   }

   getDisplaySrcId = msgApi->GetMsgID(CTLPI_NAMESPACE, CTLPI_DISPLAY_GET_SRC_MSG);
   getSegSrcId = msgApi->GetMsgID(CTLPI_NAMESPACE, CTLPI_SEG_GET_SRC_MSG);
   msgApi->SubscribeMsg(endpointId, onDisplayChgId = msgApi->GetMsgID(CTLPI_NAMESPACE, CTLPI_DISPLAY_ON_SRC_CHG_MSG), OnDisplaysChanged, nullptr);
   msgApi->SubscribeMsg(endpointId, onGameStartId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_START), OnGameStart, nullptr);
   msgApi->SubscribeMsg(endpointId, onGameEndId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_EVT_ON_GAME_END), OnGameEnd, nullptr);
   msgApi->SubscribeMsg(endpointId, onGetAuxRendererId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_MSG_GET_AUX_RENDERER), OnGetRenderer, nullptr);
   msgApi->BroadcastMsg(endpointId, onAuxRendererChgId = msgApi->GetMsgID(VPXPI_NAMESPACE, VPXPI_EVT_AUX_RENDERER_CHG), nullptr);

   msgApi->RegisterSetting(endpointId, &scoreViewProp);
   msgApi->RegisterSetting(endpointId, &backglassProp);
   msgApi->RegisterSetting(endpointId, &topperProp);
   msgApi->RegisterSetting(endpointId, &dmdProp);
   msgApi->RegisterSetting(endpointId, &fitProp);
   msgApi->RegisterSetting(endpointId, &imageSecondsProp);
   msgApi->RegisterSetting(endpointId, &maxVideoWidthProp);
   msgApi->RegisterSetting(endpointId, &notifyProp);
   msgApi->RegisterSetting(endpointId, &dmdBlackProp);
   if (dmdProp_Val[0] == '\0' && fitProp_Val[0] == '\0' && maxVideoWidthProp_Val == 0)
   {
      // The host did not load the settings: use the defaults
      LOGW("settings were not loaded by VPX: using the defaults");
      scoreViewProp_Set(scoreViewProp.stringDef.defVal);
      backglassProp_Set(backglassProp.stringDef.defVal);
      topperProp_Set(topperProp.stringDef.defVal);
      dmdProp_Set(dmdProp.stringDef.defVal);
      fitProp_Set(fitProp.stringDef.defVal);
      imageSecondsProp_Set(imageSecondsProp.intDef.defVal);
      maxVideoWidthProp_Set(maxVideoWidthProp.intDef.defVal);
      notifyProp_Set(notifyProp.boolDef.defVal);
      dmdBlackProp_Set(dmdBlackProp.boolDef.defVal);
   }
   LOGI(string("settings: ScoreView='") + scoreViewProp_Val + "' Backglass='" + backglassProp_Val + "' Topper='" + topperProp_Val + "' DMD='" + dmdProp_Val + "'");
}

ML_EXPORT void MediaLoopPluginUnload()
{
   StopAll();
   msgApi->UnsubscribeMsg(onGetAuxRendererId, OnGetRenderer, nullptr);
   msgApi->UnsubscribeMsg(onGameStartId, OnGameStart, nullptr);
   msgApi->UnsubscribeMsg(onGameEndId, OnGameEnd, nullptr);
   msgApi->UnsubscribeMsg(onDisplayChgId, OnDisplaysChanged, nullptr);
   msgApi->BroadcastMsg(endpointId, onAuxRendererChgId, nullptr);
   for (unsigned int id : { onGetAuxRendererId, onAuxRendererChgId, onGameStartId, onGameEndId, onDisplayChgId, getDisplaySrcId, getSegSrcId, getVpxApiId, getMediaApiId })
      msgApi->ReleaseMsgID(id);
   LOGI("unloaded");
   {
      std::lock_guard lock(g_logMutex);
      g_logPath.clear();
   }
   g_loggingApi = nullptr;
   vpxApi = nullptr;
   mediaApi = nullptr;
   msgApi = nullptr;
}
