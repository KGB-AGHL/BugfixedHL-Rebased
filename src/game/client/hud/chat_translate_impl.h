// chat_translate_impl.h  --  include it ONLY at the end of updater/update_checker.cpp
// (that file already works with the HTTP client; chat.cpp must not include it, because the HTTP
// library drags windows.h in, and windows.h defines macros (min, PostMessage, PlaySound) that break chat.cpp).
//
// Translates incoming chat messages inside the client: no plugin and no server of yours are needed.
//
// It is OFF by default (hud_translate 0): when it is on, the TEXT of the chat messages leaves your
// computer and is sent to a translation service (Google, then MyMemory), or to the address in
// hud_translate_url if you set one.
//
// The request goes through the client's own HTTP client (updater/http_client.h), which works in a
// separate thread, so the game never freezes. The answer is printed in the chat as a new line.
#pragma once

#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <unordered_map>
#include <utility>
#include <vector>

#include "updater/http_client.h"
#include "hud/arabic_text.h"

// these live in hud/chat.cpp
void ChatTranslate_ShowLine(const char *text);
bool ChatTranslate_IsLocalPlayer(int client);
void ChatTranslate_SendLine(const char *text, bool team); // sends text as chat (Arabic shaped, long text split)

static ConVar hud_translate("hud_translate", "0", FCVAR_BHL_ARCHIVE,
    "Translate incoming chat messages. The text of the messages is sent to a translation service (Google / MyMemory, or hud_translate_url).");
static ConVar hud_translate_lang("hud_translate_lang", "ar", FCVAR_BHL_ARCHIVE,
    "Language to translate chat messages into (ar, en, fr, ru, tr, es, de...)");
static ConVar hud_translate_own("hud_translate_own", "0", FCVAR_BHL_ARCHIVE,
    "Also translate your own messages");
static ConVar hud_translate_url("hud_translate_url", "", FCVAR_BHL_ARCHIVE,
    "Optional address of your own translation script (translate.php). Empty = Google/MyMemory directly");
static ConVar hud_translate_send("hud_translate_send", "", FCVAR_BHL_ARCHIVE,
    "Translate the messages YOU write into this language before sending them (en, fr, ru, ar...). Empty or off = disabled. The other players read the translation.");
static ConVar hud_translate_send_both("hud_translate_send_both", "0", FCVAR_BHL_ARCHIVE,
    "With hud_translate_send: also send your original text, before the translation");
static ConVar hud_translate_debug("hud_translate_debug", "0", 0,
    "Print in the console what the translation does (why a message is skipped, requests, errors)");
static ConVar hud_translate_service("hud_translate_service", "google", FCVAR_BHL_ARCHIVE,
    "Translation service: google, deepl or microsoft (deepl and microsoft need hud_translate_key). Google is used when the chosen one fails");
static ConVar hud_translate_key("hud_translate_key", "", FCVAR_BHL_ARCHIVE,
    "Your free API key for DeepL or Microsoft Translator. It is saved in config.cfg: do not share that file");
static ConVar hud_translate_region("hud_translate_region", "", FCVAR_BHL_ARCHIVE,
    "Microsoft Translator only: the region of your Azure resource (westeurope, eastus...). Empty for a global resource");
static ConVar hud_translate_email("hud_translate_email", "", FCVAR_BHL_ARCHIVE,
    "Optional e-mail address for MyMemory (raises its daily limit from 5000 to 50000 characters)");

namespace ChatTranslate
{

// ------------------------------------------------------------------ tiny JSON reader
// (only what the translation answers need; no external library)
struct JVal
{
	enum Type { Null, Bool, Num, Str, Arr, Obj };
	Type t = Null;
	std::string s;                 // string / number text / "true" "false"
	std::vector<JVal> a;           // array items, or object values
	std::vector<std::string> keys; // object keys (same order as a)

	const JVal *Get(const char *key) const
	{
		for (size_t i = 0; i < keys.size(); i++)
			if (keys[i] == key)
				return &a[i];
		return nullptr;
	}
};

class JsonParser
{
public:
	explicit JsonParser(const std::string &src)
	    : m_src(src) // own copy: the parser never points into a string that may be gone
	{
		m_p = m_src.data();
		m_e = m_src.data() + m_src.size();
	}

	bool Parse(JVal &out) { return Value(out); }

private:
	std::string m_src;
	const char *m_p = nullptr;
	const char *m_e = nullptr;
	int m_depth = 0;

	void Ws()
	{
		while (m_p < m_e && (*m_p == ' ' || *m_p == '\n' || *m_p == '\r' || *m_p == '\t'))
			++m_p;
	}

	bool Lit(const char *word, size_t n)
	{
		if ((size_t)(m_e - m_p) >= n && strncmp(m_p, word, n) == 0)
		{
			m_p += n;
			return true;
		}
		return false;
	}

	bool Value(JVal &v)
	{
		Ws();
		if (m_p >= m_e)
			return false;
		if (++m_depth > 32)
			return false;

		bool ok = false;
		const char c = *m_p;
		if (c == '[')       ok = Array(v);
		else if (c == '{')  ok = Object(v);
		else if (c == '"')  { v.t = JVal::Str; ok = String(v.s); }
		else if (c == 'n')  { v.t = JVal::Null; ok = Lit("null", 4); }
		else if (c == 't')  { v.t = JVal::Bool; v.s = "true"; ok = Lit("true", 4); }
		else if (c == 'f')  { v.t = JVal::Bool; v.s = "false"; ok = Lit("false", 5); }
		else                { v.t = JVal::Num; ok = Number(v.s); }

		--m_depth;
		return ok;
	}

	bool Number(std::string &out)
	{
		const char *b = m_p;
		while (m_p < m_e && ((*m_p >= '0' && *m_p <= '9') || *m_p == '-' || *m_p == '+' || *m_p == '.' || *m_p == 'e' || *m_p == 'E'))
			++m_p;
		if (m_p == b)
			return false;
		out.assign(b, m_p);
		return true;
	}

	bool Array(JVal &v)
	{
		v.t = JVal::Arr;
		++m_p; // [
		Ws();
		if (m_p < m_e && *m_p == ']')
		{
			++m_p;
			return true;
		}
		for (;;)
		{
			JVal item;
			if (!Value(item))
				return false;
			v.a.push_back(std::move(item));
			Ws();
			if (m_p >= m_e)
				return false;
			if (*m_p == ',') { ++m_p; continue; }
			if (*m_p == ']') { ++m_p; return true; }
			return false;
		}
	}

	bool Object(JVal &v)
	{
		v.t = JVal::Obj;
		++m_p; // {
		Ws();
		if (m_p < m_e && *m_p == '}')
		{
			++m_p;
			return true;
		}
		for (;;)
		{
			Ws();
			if (m_p >= m_e || *m_p != '"')
				return false;
			std::string key;
			if (!String(key))
				return false;
			Ws();
			if (m_p >= m_e || *m_p != ':')
				return false;
			++m_p;
			JVal item;
			if (!Value(item))
				return false;
			v.keys.push_back(std::move(key));
			v.a.push_back(std::move(item));
			Ws();
			if (m_p >= m_e)
				return false;
			if (*m_p == ',') { ++m_p; continue; }
			if (*m_p == '}') { ++m_p; return true; }
			return false;
		}
	}

	bool Hex4(unsigned &cp)
	{
		if (m_e - m_p < 4)
			return false;
		cp = 0;
		for (int i = 0; i < 4; i++)
		{
			const char h = *m_p++;
			cp <<= 4;
			if (h >= '0' && h <= '9')       cp |= (unsigned)(h - '0');
			else if (h >= 'a' && h <= 'f')  cp |= (unsigned)(h - 'a' + 10);
			else if (h >= 'A' && h <= 'F')  cp |= (unsigned)(h - 'A' + 10);
			else return false;
		}
		return true;
	}

	bool String(std::string &out)
	{
		++m_p; // opening quote
		while (m_p < m_e)
		{
			const char c = *m_p++;
			if (c == '"')
				return true;
			if (c != '\\')
			{
				out += c;
				continue;
			}
			if (m_p >= m_e)
				return false;
			const char e = *m_p++;
			switch (e)
			{
			case 'n': out += '\n'; break;
			case 't': out += '\t'; break;
			case 'r': out += '\r'; break;
			case 'b': out += '\b'; break;
			case 'f': out += '\f'; break;
			case '/': case '\\': case '"': out += e; break;
			case 'u':
			{
				unsigned cp = 0;
				if (!Hex4(cp))
					return false;
				// surrogate pair
				if (cp >= 0xD800 && cp <= 0xDBFF && m_e - m_p >= 6 && m_p[0] == '\\' && m_p[1] == 'u')
				{
					m_p += 2;
					unsigned lo = 0;
					if (!Hex4(lo))
						return false;
					cp = 0x10000 + ((cp - 0xD800) << 10) + (lo - 0xDC00);
				}
				ArabicText::detail::AppendUtf8(out, (char32_t)cp);
				break;
			}
			default:
				return false;
			}
		}
		return false;
	}
};

// ------------------------------------------------------------------ helpers
inline std::string UrlEncode(const std::string &s)
{
	static const char hex[] = "0123456789ABCDEF";
	std::string out;
	out.reserve(s.size() * 3);
	for (unsigned char c : s)
	{
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-' || c == '_' || c == '.' || c == '~')
			out += (char)c;
		else
		{
			out += '%';
			out += hex[c >> 4];
			out += hex[c & 15];
		}
	}
	return out;
}

inline std::string Trim(const std::string &s)
{
	size_t b = 0, e = s.size();
	while (b < e && (unsigned char)s[b] <= ' ') ++b;
	while (e > b && (unsigned char)s[e - 1] <= ' ') --e;
	return s.substr(b, e - b);
}

// "AR", "en", "pt-br" -> lower case; "" when empty, "off", "0" or not a language code
inline std::string NormalizeLang(const std::string &in)
{
	std::string s;
	for (char c : in)
		s += (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
	if (s == "off" || s == "0")
		return std::string();
	if (s.size() < 2 || s.size() > 7)
		return std::string();
	for (char c : s)
		if (!((c >= 'a' && c <= 'z') || c == '-'))
			return std::string();
	return s;
}

// removes "^1" style color codes and control characters
inline std::string StripCodes(const std::string &s)
{
	std::string out;
	for (size_t i = 0; i < s.size(); i++)
	{
		unsigned char c = (unsigned char)s[i];
		if (c < 0x20)
			continue;
		if (c == '^' && i + 1 < s.size() && s[i + 1] >= '0' && s[i + 1] <= '9')
		{
			++i;
			continue;
		}
		out += (char)c;
	}
	return out;
}

// rough guess of the language of a text from its alphabet (enough to skip text that is already in
// the target language, and to give MyMemory a source language)
inline std::string GuessLang(const std::string &utf8)
{
	size_t ar = 0, cy = 0, cjk = 0;
	for (unsigned char c : utf8)
	{
		if (c >= 0xD8 && c <= 0xDB) ar++;
		else if (c >= 0xD0 && c <= 0xD3) cy++;
		else if (c >= 0xE4 && c <= 0xE9) cjk++;
	}
	if (ar) return "ar";
	if (cy) return "ru";
	if (cjk) return "zh";
	return "en";
}

// "KYC: some text"  ->  "some text"
inline std::string ExtractBody(const std::string &line, const std::string &name)
{
	size_t colon = std::string::npos;
	if (!name.empty())
	{
		size_t np = line.find(name);
		if (np != std::string::npos)
			colon = line.find(':', np + name.size());
	}
	if (colon == std::string::npos)
		colon = line.find(':');
	if (colon == std::string::npos)
		return std::string();
	return Trim(line.substr(colon + 1));
}

inline bool WorthTranslating(const std::string &body, const std::string &target)
{
	if (body.size() < 3 || body[0] == '/')
		return false;

	size_t letters = 0;
	for (unsigned char c : body)
		if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c >= 0x80)
			letters++;

	if (letters < 3)
		return false;
	if (body.size() > 5 && letters * 100 / body.size() < 30) // mostly symbols / smileys
		return false;

	// already written in the target language
	if (GuessLang(body).substr(0, 2) == target.substr(0, 2))
		return false;

	return true;
}

// ------------------------------------------------------------------ service answers
inline bool ParseGoogle(const std::string &data, std::string &out, std::string &detected)
{
	JVal root;
	JsonParser p(data);
	if (!p.Parse(root) || root.t != JVal::Arr || root.a.empty() || root.a[0].t != JVal::Arr)
		return false;

	for (const JVal &seg : root.a[0].a)
		if (seg.t == JVal::Arr && !seg.a.empty() && seg.a[0].t == JVal::Str)
			out += seg.a[0].s;

	if (root.a.size() > 2 && root.a[2].t == JVal::Str)
		detected = root.a[2].s;

	return !out.empty();
}

inline std::string JsonEscape(const std::string &s)
{
	std::string out;
	for (unsigned char c : s)
	{
		switch (c)
		{
		case '"': out += "\\\""; break;
		case '\\': out += "\\\\"; break;
		case '\n': out += "\\n"; break;
		case '\r': out += "\\r"; break;
		case '\t': out += "\\t"; break;
		default:
			if (c < 0x20)
			{
				char buf[8];
				snprintf(buf, sizeof(buf), "\\u%04x", c);
				out += buf;
			}
			else
				out += (char)c;
		}
	}
	return out;
}

inline std::string Lower(std::string s)
{
	for (char &c : s)
		if (c >= 'A' && c <= 'Z')
			c = (char)(c - 'A' + 'a');
	return s;
}

// Microsoft:  [{"detectedLanguage":{"language":"en",...},"translations":[{"text":"...","to":"ar"}]}]
inline bool ParseMicrosoft(const std::string &data, std::string &out, std::string &detected)
{
	JVal root;
	JsonParser p(data);
	if (!p.Parse(root) || root.t != JVal::Arr || root.a.empty() || root.a[0].t != JVal::Obj)
		return false;

	const JVal &item = root.a[0];
	const JVal *dl = item.Get("detectedLanguage");
	if (dl && dl->t == JVal::Obj)
	{
		const JVal *lang = dl->Get("language");
		if (lang && lang->t == JVal::Str)
			detected = Lower(lang->s);
	}

	const JVal *tr = item.Get("translations");
	if (!tr || tr->t != JVal::Arr || tr->a.empty() || tr->a[0].t != JVal::Obj)
		return false;
	const JVal *text = tr->a[0].Get("text");
	if (!text || text->t != JVal::Str || text->s.empty())
		return false;

	out = text->s;
	return true;
}

// DeepL:  {"translations":[{"detected_source_language":"EN","text":"..."}]}
inline bool ParseDeepL(const std::string &data, std::string &out, std::string &detected)
{
	JVal root;
	JsonParser p(data);
	if (!p.Parse(root) || root.t != JVal::Obj)
		return false;

	const JVal *tr = root.Get("translations");
	if (!tr || tr->t != JVal::Arr || tr->a.empty() || tr->a[0].t != JVal::Obj)
		return false;

	const JVal *lang = tr->a[0].Get("detected_source_language");
	if (lang && lang->t == JVal::Str)
		detected = Lower(lang->s);

	const JVal *text = tr->a[0].Get("text");
	if (!text || text->t != JVal::Str || text->s.empty())
		return false;

	out = text->s;
	return true;
}

inline bool ParseMyMemory(const std::string &data, std::string &out)
{
	JVal root;
	JsonParser p(data);
	if (!p.Parse(root) || root.t != JVal::Obj)
		return false;

	const JVal *status = root.Get("responseStatus");
	if (!status || atoi(status->s.c_str()) != 200)
		return false;

	const JVal *rd = root.Get("responseData");
	if (!rd || rd->t != JVal::Obj)
		return false;

	const JVal *tt = rd->Get("translatedText");
	if (!tt || tt->t != JVal::Str || tt->s.empty())
		return false;

	if (tt->s.find("MYMEMORY WARNING") != std::string::npos) // daily limit reached
		return false;

	out = tt->s;
	return true;
}

// answer of translate.php:  RES|translated text|ar|END
inline bool ParseCustom(const std::string &data, std::string &out)
{
	size_t pos = data.find("RES|");
	if (pos == std::string::npos)
		return false;
	std::string rest = data.substr(pos + 4);
	size_t end = rest.rfind("|END");
	if (end == std::string::npos)
		return false;
	rest = rest.substr(0, end);
	size_t bar = rest.rfind('|');
	if (bar != std::string::npos)
		rest = rest.substr(0, bar);
	out = Trim(rest);
	return !out.empty();
}

// ------------------------------------------------------------------ debug output
inline void Dbg(const char *fmt, ...)
{
	if (!hud_translate_debug.GetBool())
		return;
	char buf[600];
	va_list args;
	va_start(args, fmt);
	vsnprintf(buf, sizeof(buf), fmt, args);
	va_end(args);
	ConPrintf("[tr] %s\n", buf);
}

// ------------------------------------------------------------------ the translation job
struct Job
{
	std::string key;    // cache key
	std::string body;   // text to translate (normal Arabic order)
	std::string who;    // player name
	std::string target; // target language
	bool outgoing = false;     // true: it is a message YOU wrote, the translation is SENT to the others
	bool team = false;         // outgoing: say_team instead of say
	bool originalSent = false; // outgoing: the original text was already sent
};

inline std::unordered_map<std::string, std::string> &Cache()
{
	static std::unordered_map<std::string, std::string> cache;
	return cache;
}

inline int &Pending()
{
	static int pending = 0;
	return pending;
}

inline double &GooglePausedUntil()
{
	static double until = 0.0;
	return until;
}

// Language of each translated text (the cache keeps the translation only)
inline std::unordered_map<std::string, std::string> &LangCache()
{
	static std::unordered_map<std::string, std::string> cache;
	return cache;
}

// Language of the last player whose message was translated (for hud_translate_reply)
inline std::string &LastSpeakerLang()
{
	static std::string lang;
	return lang;
}

inline std::string Upper(std::string s)
{
	for (char &c : s)
		if (c >= 'a' && c <= 'z')
			c = (char)(c - 'a' + 'A');
	return s;
}

// [ Name | EN > AR ] translated text      (EN = the language the player wrote in)
inline void Show(const Job &job, const std::string &translated)
{
	std::string from;
	auto it = LangCache().find(job.key);
	if (it != LangCache().end())
		from = it->second;
	if (from.empty())
		from = GuessLang(job.body);
	from = from.substr(0, from.find('-')); // zh-CN -> zh

	if (!from.empty())
		LastSpeakerLang() = Lower(from);

	std::string line = "^8[ " + job.who + " | " + Upper(from.empty() ? "?" : from) + " > " + Upper(job.target) + " ]^0 " + translated;
	ChatTranslate_ShowLine(line.c_str());
}

// every job ends here, exactly once
inline void Done(const Job &job, const std::string &translated, const std::string &detected)
{
	if (Pending() > 0)
		Pending()--;

	const bool sameLang = !detected.empty() && detected.substr(0, 2) == job.target.substr(0, 2);
	const bool usable = !translated.empty() && translated != job.body && !sameLang;

	if (usable)
	{
		if (Cache().size() > 500)
		{
			Cache().clear();
			LangCache().clear();
		}
		Cache()[job.key] = translated;
		LangCache()[job.key] = detected;
	}

	if (job.outgoing)
	{
		if (usable)
		{
			ChatTranslate_SendLine(translated.c_str(), job.team);
		}
		else
		{
			// never lose the message: send what you wrote
			Dbg("outgoing: no usable translation, sending your original text");
			if (!job.originalSent)
				ChatTranslate_SendLine(job.body.c_str(), job.team);
		}
		return;
	}

	if (!usable)
	{
		Dbg(sameLang ? "already in the target language" : "no usable translation");
		return;
	}

	Show(job, translated);
}

inline void StartGoogle(const Job &job);
inline void StartMyMemory(const Job &job);
inline void StartService(const Job &job);

// A key service that refused (bad key, monthly limit reached, too many requests) is left alone a while
inline double &KeyServicePausedUntil()
{
	static double until = 0.0;
	return until;
}

inline void KeyServiceFailed(const char *service, const std::string &error)
{
	Dbg("%s failed: %s", service, error.c_str());

	const bool refused = error.find("401") != std::string::npos || error.find("403") != std::string::npos
		|| error.find("429") != std::string::npos || error.find("456") != std::string::npos;
	if (refused)
	{
		KeyServicePausedUntil() = gEngfuncs.GetAbsoluteTime() + 600.0;
		ConPrintf("Translation: %s refused the request (key, region or monthly limit?). Google is used for 10 minutes.\n", service);
	}
}

// DeepL wants upper case codes, and a variant for English and Portuguese
inline std::string DeepLTarget(const std::string &target)
{
	std::string t = Lower(target);
	if (t == "en")
		return "EN-US";
	if (t == "pt")
		return "PT-BR";
	if (t == "zh-cn" || t == "zh")
		return "ZH";
	std::string up;
	for (char c : t)
		up += (c >= 'a' && c <= 'z') ? (char)(c - 'a' + 'A') : c;
	return up;
}

inline void StartDeepL(const Job &job)
{
	const std::string key = hud_translate_key.GetString();

	// Free keys end with ":fx" and have their own address
	const bool freeKey = key.size() > 3 && key.compare(key.size() - 3, 3, ":fx") == 0;
	const std::string url = freeKey ? "https://api-free.deepl.com/v2/translate" : "https://api.deepl.com/v2/translate";

	Dbg("asking deepl");
	CHttpClient::Request req(url);
	req.AddHeader("Authorization: DeepL-Auth-Key " + key);
	req.AddHeader("Content-Type: application/x-www-form-urlencoded");
	req.SetPostData("text=" + UrlEncode(job.body) + "&target_lang=" + UrlEncode(DeepLTarget(job.target)));
	req.SetCallback([job](CHttpClient::Response &resp) {
		if (!resp.IsSuccess())
		{
			KeyServiceFailed("DeepL", resp.GetError());
			StartGoogle(job);
			return;
		}

		std::string out, detected;
		if (ParseDeepL(std::string(resp.GetResponseData().data(), resp.GetResponseData().size()), out, detected))
			Done(job, out, detected);
		else
			StartGoogle(job);
	});
	CHttpClient::Get().Get(req);
}

inline void StartMicrosoft(const Job &job)
{
	const std::string url = "https://api.cognitive.microsofttranslator.com/translate?api-version=3.0&to=" + UrlEncode(job.target);

	Dbg("asking microsoft");
	CHttpClient::Request req(url);
	req.AddHeader(std::string("Ocp-Apim-Subscription-Key: ") + hud_translate_key.GetString());
	const std::string region = hud_translate_region.GetString();
	if (!region.empty())
		req.AddHeader("Ocp-Apim-Subscription-Region: " + region);
	req.AddHeader("Content-Type: application/json; charset=UTF-8");
	req.SetPostData("[{\"Text\":\"" + JsonEscape(job.body) + "\"}]");
	req.SetCallback([job](CHttpClient::Response &resp) {
		if (!resp.IsSuccess())
		{
			KeyServiceFailed("Microsoft", resp.GetError());
			StartGoogle(job);
			return;
		}

		std::string out, detected;
		if (ParseMicrosoft(std::string(resp.GetResponseData().data(), resp.GetResponseData().size()), out, detected))
			Done(job, out, detected);
		else
			StartGoogle(job);
	});
	CHttpClient::Get().Get(req);
}

// The service chosen in hud_translate_service; Google when it has no key or refused lately
inline void StartService(const Job &job)
{
	const std::string service = Lower(hud_translate_service.GetString());
	const bool hasKey = hud_translate_key.GetString()[0] != 0;
	const bool paused = gEngfuncs.GetAbsoluteTime() < KeyServicePausedUntil();

	if (hasKey && !paused && service == "deepl")
		StartDeepL(job);
	else if (hasKey && !paused && service == "microsoft")
		StartMicrosoft(job);
	else
	{
		if ((service == "deepl" || service == "microsoft") && !hasKey)
			Dbg("%s needs hud_translate_key, using google", service.c_str());
		StartGoogle(job);
	}
}

inline void StartCustom(const Job &job, const std::string &baseUrl)
{
	std::string url = baseUrl;
	url += (url.find('?') == std::string::npos) ? "?" : "&";
	url += "text=" + UrlEncode(job.body) + "&from=auto&to=" + UrlEncode(job.target);

	Dbg("asking your script: %s", url.substr(0, 120).c_str());
	CHttpClient::Request req(url);
	req.SetCallback([job](CHttpClient::Response &resp) {
		std::string out;
		if (!resp.IsSuccess())
			Dbg("your script failed: %s", resp.GetError().c_str());
		if (resp.IsSuccess() && ParseCustom(std::string(resp.GetResponseData().data(), resp.GetResponseData().size()), out))
			Done(job, out, std::string());
		else
			StartService(job); // your script is down: use the services
	});
	CHttpClient::Get().Get(req);
}

inline void StartGoogle(const Job &job)
{
	if (gEngfuncs.GetAbsoluteTime() < GooglePausedUntil())
	{
		Dbg("google is paused (it answered 429), using MyMemory");
		StartMyMemory(job);
		return;
	}

	std::string url = "https://translate.googleapis.com/translate_a/single?client=gtx&sl=auto&tl=" + UrlEncode(job.target) + "&dt=t&q=" + UrlEncode(job.body);

	Dbg("asking google");
	CHttpClient::Request req(url);
	req.AddHeader("User-Agent: Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 (KHTML, like Gecko) Chrome/120.0 Safari/537.36");
	req.SetCallback([job](CHttpClient::Response &resp) {
		if (!resp.IsSuccess())
		{
			Dbg("google failed: %s", resp.GetError().c_str());
			// 429: Google blocks this address for a while, do not insist
			if (resp.GetError().find("429") != std::string::npos)
				GooglePausedUntil() = gEngfuncs.GetAbsoluteTime() + 900.0;
			StartMyMemory(job);
			return;
		}

		std::string out, detected;
		if (ParseGoogle(std::string(resp.GetResponseData().data(), resp.GetResponseData().size()), out, detected))
			Done(job, out, detected);
		else
			StartMyMemory(job);
	});
	CHttpClient::Get().Get(req);
}

inline void StartMyMemory(const Job &job)
{
	const std::string src = GuessLang(job.body);
	if (src.substr(0, 2) == job.target.substr(0, 2))
	{
		Done(job, std::string(), std::string());
		return;
	}

	std::string url = "https://api.mymemory.translated.net/get?q=" + UrlEncode(job.body) + "&langpair=" + UrlEncode(src + "|" + job.target);
	const std::string email = hud_translate_email.GetString();
	if (!email.empty())
		url += "&de=" + UrlEncode(email);

	Dbg("asking mymemory (%s)", (src + "|" + job.target).c_str());
	CHttpClient::Request req(url);
	req.SetCallback([job](CHttpClient::Response &resp) {
		std::string out;
		if (!resp.IsSuccess())
			Dbg("mymemory failed: %s", resp.GetError().c_str());
		if (resp.IsSuccess() && ParseMyMemory(std::string(resp.GetResponseData().data(), resp.GetResponseData().size()), out))
			Done(job, out, std::string());
		else
			Done(job, std::string(), std::string());
	});
	CHttpClient::Get().Get(req);
}

// ------------------------------------------------------------------ entry point
// Call it for every chat line received from a player.
//   client  = index of the player who wrote it (0 = server / console: ignored)
//   line    = the chat line as received ("<color>Name: text")
//   name    = the name of the player
void OnChatLine(int client, const char *line, const char *name)
{
	if (!hud_translate.GetBool())
	{
		Dbg("hud_translate is 0: type  hud_translate 1");
		return;
	}
	if (client <= 0 || !line || !name)
		return;

	if (!hud_translate_own.GetBool() && ChatTranslate_IsLocalPlayer(client))
	{
		Dbg("skipped: your own message (hud_translate_own 0)");
		return;
	}

	// target language: your language, Arabic if the setting is not a language code
	std::string target = NormalizeLang(hud_translate_lang.GetString());
	if (target.empty())
		target = "ar";

	std::string body = StripCodes(ExtractBody(line, name));

	// text shaped by another client / the server plugin: back to normal order first
	body = ArabicText::ToLogicalUtf8(body);
	body = Trim(body);

	if (!WorthTranslating(body, target))
	{
		Dbg("skipped (too short / symbols only / already in %s): %s", target.c_str(), body.substr(0, 60).c_str());
		return;
	}

	Job job;
	job.key = target + "|" + body;
	job.body = body;
	job.who = name;
	job.target = target;

	auto it = Cache().find(job.key);
	if (it != Cache().end())
	{
		Dbg("from the cache");
		Show(job, it->second);
		return;
	}

	if (Pending() >= 6) // too many requests waiting: drop this one
	{
		Dbg("too many requests waiting, message dropped");
		return;
	}
	Pending()++;

	const std::string custom = hud_translate_url.GetString();
	if (!custom.empty())
		StartCustom(job, custom);
	else
		StartService(job);
}

bool SendTranslated(const char *text, bool team)
{
	const std::string target = NormalizeLang(hud_translate_send.GetString());
	if (target.empty() || !text)
		return false;

	std::string body = Trim(ArabicText::ToLogicalUtf8(text));

	// commands, very short text, smileys and text that is already in the target language
	// are sent as usual
	if (!WorthTranslating(body, target))
		return false;

	Job job;
	job.key = target + "|" + body;
	job.body = body;
	job.target = target;
	job.outgoing = true;
	job.team = team;

	if (hud_translate_send_both.GetBool())
	{
		ChatTranslate_SendLine(body.c_str(), team);
		job.originalSent = true;
	}

	auto it = Cache().find(job.key);
	if (it != Cache().end())
	{
		Dbg("outgoing: from the cache");
		ChatTranslate_SendLine(it->second.c_str(), team);
		return true;
	}

	Pending()++;

	const std::string custom = hud_translate_url.GetString();
	if (!custom.empty())
		StartCustom(job, custom);
	else
		StartService(job);

	return true;
}

} // namespace ChatTranslate

// Answer in the language of the last player whose message was translated
CON_COMMAND(hud_translate_reply, "Translate what you write into the language of the last translated player (hud_translate_reply off = stop)")
{
	if (gEngfuncs.Cmd_Argc() > 1 && !strcmp(gEngfuncs.Cmd_Argv(1), "off"))
	{
		gEngfuncs.pfnClientCmd("hud_translate_send \"\"\n");
		ConPrintf("Translation of your messages: off\n");
		return;
	}

	const std::string lang = ChatTranslate::LastSpeakerLang();
	if (lang.empty() || lang.size() > 5)
	{
		ConPrintf("hud_translate_reply: no translated message yet\n");
		return;
	}

	for (char c : lang)
	{
		if (!(c >= 'a' && c <= 'z'))
		{
			ConPrintf("hud_translate_reply: unknown language\n");
			return;
		}
	}

	char cmd[64];
	snprintf(cmd, sizeof(cmd), "hud_translate_send %s\n", lang.c_str());
	gEngfuncs.pfnClientCmd(cmd);
	ConPrintf("Your messages are now translated into %s\n", lang.c_str());
}
