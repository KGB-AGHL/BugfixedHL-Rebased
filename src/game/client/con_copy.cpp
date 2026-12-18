// con_copy: copies the whole console to the clipboard.
//
// The console window belongs to GameUI (not to this client), so it cannot get "select all" itself.
// The engine's own "condump" writes the console into condumpNN.txt; this command runs it, reads that
// file on the next frames, puts the text on the clipboard and deletes the file again.

#include <cstdio>
#include <string>
#include <vector>
#include <tier1/strtools.h>
#include <vgui/ISystem.h>
#include <vgui_controls/Controls.h>
#include <convar.h>

#include "hud.h"
#include "cl_util.h"
#include "console.h"

namespace
{
int s_iIndex = -1;
double s_flDeadline = 0;

std::string DumpName(int i)
{
	char name[32];
	snprintf(name, sizeof(name), "condump%02d.txt", i);
	return name;
}

// The engine writes it into the game folder (or next to hl.exe on some builds)
std::string FindDump(int i)
{
	const char *gameDir = gEngfuncs.pfnGetGameDirectory();
	const std::string paths[] = {
		std::string(gameDir && gameDir[0] ? gameDir : "valve") + "/" + DumpName(i),
		DumpName(i),
	};

	for (const std::string &path : paths)
	{
		if (FILE *f = fopen(path.c_str(), "rb"))
		{
			fclose(f);
			return path;
		}
	}

	return "";
}

bool ReadAll(const std::string &path, std::string &out)
{
	FILE *f = fopen(path.c_str(), "rb");
	if (!f)
		return false;

	char buffer[4096];
	size_t read;
	out.clear();
	while ((read = fread(buffer, 1, sizeof(buffer), f)) > 0)
		out.append(buffer, read);
	fclose(f);
	return true;
}
}

CON_COMMAND(con_copy, "Copies the whole console text to the clipboard")
{
	if (s_iIndex >= 0)
		return;

	// condump takes the first free number
	for (int i = 0; i < 100; i++)
	{
		if (FindDump(i).empty())
		{
			s_iIndex = i;
			break;
		}
	}

	if (s_iIndex < 0)
	{
		ConPrintf("con_copy: condump00.txt ... condump99.txt all exist, delete them first.\n");
		return;
	}

	s_flDeadline = gEngfuncs.GetAbsoluteTime() + 3.0;
	gEngfuncs.pfnClientCmd("condump\n");
}

// Called every frame from HUD_Frame
void ConCopy_Frame()
{
	if (s_iIndex < 0)
		return;

	const std::string path = FindDump(s_iIndex);
	if (path.empty())
	{
		if (gEngfuncs.GetAbsoluteTime() > s_flDeadline)
		{
			ConPrintf("con_copy: the console could not be dumped.\n");
			s_iIndex = -1;
		}
		return;
	}

	s_iIndex = -1;

	std::string text;
	if (!ReadAll(path, text))
	{
		ConPrintf("con_copy: %s could not be read.\n", path.c_str());
		return;
	}
	remove(path.c_str());

	// UTF-8 normally; anything else is copied byte by byte
	std::vector<wchar_t> wide(text.size() + 1);
	int count = V_UTF8ToUnicode(text.c_str(), wide.data(), (int)(wide.size() * sizeof(wchar_t)));
	if (count <= 0 && !text.empty())
	{
		for (size_t i = 0; i < text.size(); i++)
			wide[i] = (unsigned char)text[i];
		wide[text.size()] = 0;
	}

	vgui2::system()->SetClipboardText(wide.data(), (int)wcslen(wide.data()));

	int lines = 0;
	for (char c : text)
		lines += (c == '\n');
	ConPrintf("con_copy: %d lines copied to the clipboard.\n", lines);
}
