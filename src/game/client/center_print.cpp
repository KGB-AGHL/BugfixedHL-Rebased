// Center print (print_center) drawn with the chat font: UTF-8 text (Arabic names!) is shown correctly,
// and the message is removed when a map or a server changes.
//
// The engine's own center print only knows an 8-bit font and keeps showing text through server changes,
// spectator mode and intermission.

#include <algorithm>
#include <string>
#include <vector>
#include <tier1/strtools.h>
#include <vgui/ISurface.h>
#include <vgui_controls/Controls.h>
#include <vgui_controls/Panel.h>
#include <convar.h>

#include "hud.h"
#include "cl_util.h"
#include "hud/arabic_text.h"
#include "vgui/client_viewport.h"

static ConVar hud_centerprint_vgui("hud_centerprint_vgui", "1", FCVAR_BHL_ARCHIVE, "Draw print_center messages with the chat font (UTF-8 and Arabic work); 0 = engine's own center print");

namespace
{
constexpr int MAX_LINES = 8;
constexpr float MIN_TIME = 1.5f;

vgui2::HFont GetCenterFont()
{
	// the font that already draws the Arabic chat
	auto chat = vgui2::scheme()->GetScheme("ChatScheme");
	if (chat)
	{
		if (auto scheme = vgui2::scheme()->GetIScheme(chat))
		{
			if (auto font = scheme->GetFont("ChatFont", false))
				return font;
		}
	}

	return 0;
}

class CCenterPrintPanel : public vgui2::Panel
{
	DECLARE_CLASS_SIMPLE(CCenterPrintPanel, vgui2::Panel);

public:
	explicit CCenterPrintPanel(vgui2::Panel *parent)
	    : BaseClass(parent, "CenterPrintPanel")
	{
		SetPaintBackgroundEnabled(false);
		SetMouseInputEnabled(false);
		SetKeyBoardInputEnabled(false);
		SetPos(0, 0);
		FitToScreen();
		SetVisible(true);
	}

	void Show(const char *text)
	{
		m_Lines.clear();

		std::string line;
		for (const char *c = text; ; ++c)
		{
			if (*c == '\n' || *c == 0)
			{
				m_Lines.push_back(ParseLine(line));
				line.clear();

				if (*c == 0 || (int)m_Lines.size() >= MAX_LINES)
					break;
			}
			else
			{
				line += *c;
			}
		}

		float seconds = gEngfuncs.pfnGetCvarFloat("scr_centertime");
		if (seconds < MIN_TIME)
			seconds = MIN_TIME;
		m_flEnd = gEngfuncs.GetAbsoluteTime() + seconds;
	}

	void Clear()
	{
		m_Lines.clear();
		m_flEnd = 0;
	}

	void PerformLayout() override
	{
		FitToScreen();
	}

	void Paint() override
	{
		if (m_Lines.empty())
			return;

		if (gEngfuncs.GetAbsoluteTime() > m_flEnd)
		{
			m_Lines.clear();
			return;
		}

		const vgui2::HFont font = GetCenterFont();
		if (!font)
			return;

		int sw, sh;
		GetSize(sw, sh);
		const int lineH = vgui2::surface()->GetFontTall(font) + 2;
		int y = (int)(sh * 0.30f) - (int)m_Lines.size() * lineH / 2;

		vgui2::surface()->DrawSetTextFont(font);
		for (const Line &line : m_Lines)
		{
			int lineW = 0;
			for (const Segment &seg : line)
			{
				int tw = 0, th = 0;
				vgui2::surface()->GetTextSize(font, seg.text.c_str(), tw, th);
				lineW += tw;
			}

			int x = (sw - lineW) / 2;
			for (const Segment &seg : line)
			{
				int tw = 0, th = 0;
				vgui2::surface()->GetTextSize(font, seg.text.c_str(), tw, th);

				// shadow, then the text
				vgui2::surface()->DrawSetTextColor(0, 0, 0, 255);
				vgui2::surface()->DrawSetTextPos(x + 1, y + 1);
				vgui2::surface()->DrawPrintText(seg.text.c_str(), (int)seg.text.size());
				vgui2::surface()->DrawSetTextColor(seg.color.r(), seg.color.g(), seg.color.b(), 255);
				vgui2::surface()->DrawSetTextPos(x, y);
				vgui2::surface()->DrawPrintText(seg.text.c_str(), (int)seg.text.size());

				x += tw;
			}

			y += lineH;
		}
	}

private:
	struct Segment
	{
		std::wstring text;
		::Color color;
	};
	using Line = std::vector<Segment>;

	static std::wstring ToWide(const std::string &utf8)
	{
		// shaped and reordered, like every other Arabic text of the client
		const std::string visual = ArabicText::ToVisualUtf8(utf8);
		wchar_t wide[512];
		V_UTF8ToUnicode(visual.c_str(), wide, sizeof(wide));
		return wide;
	}

	// ^1..^8 change the color, ^0 and ^9 go back to white (as in the chat and the scoreboard).
	// hud_colortext 0 shows the codes as they are, 2 removes them without colors.
	static Line ParseLine(const std::string &text)
	{
		const ::Color white(255, 255, 255, 255);
		const ColorCodeAction action = gHUD.GetColorCodeAction();

		Line line;
		if (action == ColorCodeAction::Ignore)
		{
			line.push_back({ ToWide(text), white });
			return line;
		}

		::Color color = white;
		std::string part;
		std::string plain; // without the codes, to know the direction of the whole line
		for (size_t i = 0; i < text.size(); i++)
		{
			if (IsColorCode(text.c_str() + i))
			{
				if (!part.empty())
					line.push_back({ ToWide(part), color });
				part.clear();

				const int code = text[i + 1] - '0';
				if (action == ColorCodeAction::Handle && code >= 1 && code <= 8)
					color = gHUD.GetColorCodeColor(code);
				else
					color = white;

				i++;
				continue;
			}

			part += text[i];
			plain += text[i];
		}
		if (!part.empty())
			line.push_back({ ToWide(part), color });

		// An Arabic line is read from the right: its colored parts are placed from right to left
		std::u32string cps;
		if (line.size() > 1 && ArabicText::detail::DecodeUtf8(plain, cps) && ArabicText::detail::IsRtlParagraph(cps))
			std::reverse(line.begin(), line.end());

		return line;
	}

	void FitToScreen()
	{
		int w, h;
		vgui2::surface()->GetScreenSize(w, h);
		SetSize(w, h);
	}

	std::vector<Line> m_Lines;
	float m_flEnd = 0;
};

vgui2::DHANDLE<CCenterPrintPanel> s_hPanel;
}

void CenterPrint_Show(const char *text)
{
	if (!text)
		return;

	if (!hud_centerprint_vgui.GetBool() || !g_pViewport || !vgui2::surface())
	{
		gEngfuncs.pfnCenterPrint(text);
		return;
	}

	if (!s_hPanel.Get())
		s_hPanel = new CCenterPrintPanel(g_pViewport);

	s_hPanel->Show(text);
}

// New map or server: nothing of the old messages may stay on the screen
void CenterPrint_Clear()
{
	if (s_hPanel.Get())
		s_hPanel->Clear();
}
