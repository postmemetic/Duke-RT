/*
** gameconfigfile.cpp
** An .ini parser specifically for zdoom.ini
**
**---------------------------------------------------------------------------
** Copyright 1998-2008 Randy Heit
** All rights reserved.
**
** Redistribution and use in source and binary forms, with or without
** modification, are permitted provided that the following conditions
** are met:
**
** 1. Redistributions of source code must retain the above copyright
**    notice, this list of conditions and the following disclaimer.
** 2. Redistributions in binary form must reproduce the above copyright
**    notice, this list of conditions and the following disclaimer in the
**    documentation and/or other materials provided with the distribution.
** 3. The name of the author may not be used to endorse or promote products
**    derived from this software without specific prior written permission.
**
** THIS SOFTWARE IS PROVIDED BY THE AUTHOR ``AS IS'' AND ANY EXPRESS OR
** IMPLIED WARRANTIES, INCLUDING, BUT NOT LIMITED TO, THE IMPLIED WARRANTIES
** OF MERCHANTABILITY AND FITNESS FOR A PARTICULAR PURPOSE ARE DISCLAIMED.
** IN NO EVENT SHALL THE AUTHOR BE LIABLE FOR ANY DIRECT, INDIRECT,
** INCIDENTAL, SPECIAL, EXEMPLARY, OR CONSEQUENTIAL DAMAGES (INCLUDING, BUT
** NOT LIMITED TO, PROCUREMENT OF SUBSTITUTE GOODS OR SERVICES; LOSS OF USE,
** DATA, OR PROFITS; OR BUSINESS INTERRUPTION) HOWEVER CAUSED AND ON ANY
** THEORY OF LIABILITY, WHETHER IN CONTRACT, STRICT LIABILITY, OR TORT
** (INCLUDING NEGLIGENCE OR OTHERWISE) ARISING IN ANY WAY OUT OF THE USE OFf
** THIS SOFTWARE, EVEN IF ADVISED OF THE POSSIBILITY OF SUCH DAMAGE.
**---------------------------------------------------------------------------
**
*/

#include <stdio.h>

#include "gameconfigfile.h"
#include "nri_cpu_config_migration.h"
#include "c_cvars.h"
#include "c_dispatch.h"
#include "c_bind.h"
#include "m_argv.h"
#include "cmdlib.h"
#include "i_specialpaths.h"
#include "printf.h"
#include "gamecontrol.h"
#include "version.h"
#ifdef HAVE_NRI
#include "nri/renderer/nri_settings_profiles.h"
#endif

#define LASTRUNVERSION "11"

#if !defined _MSC_VER && !defined __APPLE__
#include "i_system.h"  // for SHARE_DIR
#endif // !_MSC_VER && !__APPLE__

FGameConfigFile::FGameConfigFile ()
{
#ifdef __APPLE__
	FString user_docs, user_app_support, local_app_support;
	M_GetMacSearchDirectories(user_docs, user_app_support, local_app_support);
#endif

	FString pathname;

	OkayToWrite = false;	// Do not allow saving of the config before DoKeySetup()
	bModSetup = false;
	pathname = GetConfigPath (true);
	ChangePathName (pathname.GetChars());
	LoadConfigFile ();

	// If zdoom.ini was read from the program directory, switch
	// to the user directory now. If it was read from the user
	// directory, this effectively does nothing.
	pathname = GetConfigPath (false);
	ChangePathName (pathname.GetChars());

	// Set default IWAD search paths if none present
	if (!SetSection ("GameSearch.Directories"))
	{
		SetSection ("GameSearch.Directories", true);
		SetValueForKey ("Path", ".", true);
		SetValueForKey ("Path", "./*", true);
#ifdef __APPLE__
		SetValueForKey ("Path", user_docs + "/*", true);
		SetValueForKey ("Path", user_app_support + "/EDuke32", true);
		SetValueForKey ("Path", user_app_support + "/JFDuke32", true);
		SetValueForKey ("Path", user_app_support + "/NBlood", true);
		SetValueForKey ("Path", user_app_support + "/Raze/*", true);
		SetValueForKey ("Path", user_app_support + "/*", true);
		SetValueForKey ("Path", "$PROGDIR", true);
		SetValueForKey ("Path", "$PROGDIR/*", true);
		SetValueForKey ("Path", local_app_support + "/EDuke32", true);
		SetValueForKey ("Path", local_app_support + "/JFDuke32", true);
		SetValueForKey ("Path", local_app_support + "/NBlood", true);
		SetValueForKey ("Path", local_app_support + "/JFSW", true);
		SetValueForKey ("Path", local_app_support + "/VoidSW", true);
		SetValueForKey ("Path", local_app_support + "/Raze/*", true);
		SetValueForKey ("Path", local_app_support + "/*", true);

#elif !defined(__unix__)
		SetValueForKey ("Path", "$PROGDIR", true);
		SetValueForKey ("Path", "$PROGDIR/*", true);
#else
		SetValueForKey ("Path", "$HOME/" GAME_DIR, true);
		SetValueForKey ("Path", "$HOME/" GAME_DIR "/*", true);
		// Arch Linux likes them in /usr/share/raze
		// Debian likes them in /usr/share/games/raze
		// I assume other distributions don't do anything radically different
		SetValueForKey ("Path", "/opt/" GAMENAMELOWERCASE, true);
		SetValueForKey ("Path", "/usr/share/" GAMENAMELOWERCASE, true);
		SetValueForKey ("Path", "/usr/share/" GAMENAMELOWERCASE "/*", true);
		SetValueForKey ("Path", "/usr/share/games/" GAMENAMELOWERCASE, true);
		SetValueForKey ("Path", "/usr/share/games/" GAMENAMELOWERCASE "/*", true);
		SetValueForKey ("Path", "/usr/local/share/" GAMENAMELOWERCASE, true);
		SetValueForKey ("Path", "/usr/local/share/" GAMENAMELOWERCASE "/*", true);
		SetValueForKey ("Path", "/usr/local/share/games/" GAMENAMELOWERCASE, true);
		SetValueForKey ("Path", "/usr/local/share/games/" GAMENAMELOWERCASE "/*", true);
		SetValueForKey ("Path", "/usr/share/games/jfduke3d", true);
		SetValueForKey ("Path", "/usr/share/games/eduke32", true);
		SetValueForKey ("Path", "/usr/share/games/nblood", true);
		SetValueForKey ("Path", "/usr/share/games/jfsw", true);
		SetValueForKey ("Path", "/usr/share/games/voidsw", true);
		SetValueForKey ("Path", "/usr/local/share/games/eduke32", true);
		SetValueForKey ("Path", "/usr/local/share/games/jfduke3d", true);
		SetValueForKey ("Path", "/usr/local/share/games/nblood", true);
		SetValueForKey ("Path", "/usr/local/share/games/jfsw", true);
		SetValueForKey ("Path", "/usr/local/share/games/voidsw", true);

#endif
		SetValueForKey ("Path", "$STEAM", true); // also covers GOG.
	}

	// Set default search paths if none present
	if (!SetSection ("FileSearch.Directories"))
	{
		SetSection ("FileSearch.Directories", true);
#ifdef __APPLE__
		SetValueForKey ("Path", user_docs, true);
		SetValueForKey ("Path", user_app_support + "/" GAME_DIR, true);
		SetValueForKey ("Path", "$PROGDIR", true);
		SetValueForKey ("Path", local_app_support + "/" GAME_DIR, true);
#elif !defined(__unix__)
		SetValueForKey ("Path", "$PROGDIR", true);
		SetValueForKey ("Path", "$GAMEDIR", true);
#else
		SetValueForKey ("Path", "$HOME/" GAME_DIR, true);
		SetValueForKey ("Path", "/usr/share/" GAMENAMELOWERCASE, true);
		SetValueForKey ("Path", "/usr/share/" GAMENAMELOWERCASE "/*", true);
		SetValueForKey ("Path", "/usr/share/games/" GAMENAMELOWERCASE, true);
		SetValueForKey ("Path", "/usr/share/games/" GAMENAMELOWERCASE "/*", true);
		SetValueForKey ("Path", "/usr/local/share/" GAMENAMELOWERCASE, true);
		SetValueForKey ("Path", "/usr/local/share/" GAMENAMELOWERCASE "/*", true);
		SetValueForKey ("Path", "/usr/local/share/games/" GAMENAMELOWERCASE, true);
		SetValueForKey ("Path", "/usr/local/share/games/" GAMENAMELOWERCASE "/*", true);
		SetValueForKey ("Path", "/usr/share/games/jfduke3d", true);
		SetValueForKey ("Path", "/usr/share/games/eduke32", true);
		SetValueForKey ("Path", "/usr/share/games/nblood", true);
		SetValueForKey ("Path", "/usr/local/share/games/jfduke3d", true);
		SetValueForKey ("Path", "/usr/local/share/games/eduke32", true);
		SetValueForKey ("Path", "/usr/local/share/games/nblood", true);
#endif
	}

	// Set default search paths if none present
	if (!SetSection("SoundfontSearch.Directories"))
	{
		SetSection("SoundfontSearch.Directories", true);
#ifdef __APPLE__
		SetValueForKey("Path", user_docs + "/soundfonts", true);
		SetValueForKey("Path", user_app_support +  "/" GAME_DIR "/soundfonts", true);
		SetValueForKey("Path", "$PROGDIR/soundfonts", true);
		SetValueForKey("Path", local_app_support +  "/" GAME_DIR "/soundfonts", true);
#elif !defined(__unix__)
		SetValueForKey("Path", "$PROGDIR/soundfonts", true);
#else
		SetValueForKey("Path", "$HOME/" GAME_DIR "/soundfonts", true);
		SetValueForKey("Path", "/usr/share/" GAMENAMELOWERCASE "/soundfonts", true);
		SetValueForKey("Path", "/usr/share/games/" GAMENAMELOWERCASE "/soundfonts", true);
		SetValueForKey("Path", "/usr/local/share/" GAMENAMELOWERCASE "/soundfonts", true);
		SetValueForKey("Path", "/usr/local/share/games/" GAMENAMELOWERCASE "/soundfonts", true);
#endif
	}

	// Add some self-documentation.
	SetSectionNote("GameSearch.Directories",
		"# These are the directories to automatically search for game data.\n"
		"# Each directory should be on a separate line, preceded by Path=\n");
	SetSectionNote("FileSearch.Directories",
		"# These are the directories to search for add-ons added with the -file\n"
		"# command line parameter, if they cannot be found with the path\n"
		"# as-is. Layout is the same as for GameSearch.Directories\n");
	SetSectionNote("SoundfontSearch.Directories",
		"# These are the directories to search for soundfonts that let listed in the menu.\n"
		"# Layout is the same as for GameSearch.Directories\n");
}

FGameConfigFile::~FGameConfigFile ()
{
}

namespace
{
const char* FindStartupSetOverride(const char* name)
{
	if (Args == nullptr || name == nullptr || *name == '\0')
	{
		return nullptr;
	}

	const char* value = nullptr;
	for (int i = 1; i + 2 < Args->NumArgs(); ++i)
	{
		if (stricmp(Args->GetArg(i), "+set") == 0 &&
			stricmp(Args->GetArg(i + 1), name) == 0)
		{
			// Match normal command-line processing: the last assignment wins.
			value = Args->GetArg(i + 2);
		}
	}
	return value;
}

void ApplyEarlyNriDiagnosticOverrides()
{
	static bool applied = false;
	if (applied)
	{
		return;
	}
	applied = true;

	static constexpr const char* diagnosticCvars[] = {
		"nri_validation",
		"nri_apivalidation",
		"nri_dred",
	};
	for (const char* name : diagnosticCvars)
	{
		const char* value = FindStartupSetOverride(name);
		FBaseCVar* cvar = value != nullptr ? FindCVar(name, nullptr) : nullptr;
		if (cvar != nullptr)
		{
			cvar->SetGenericRep(value, CVAR_String);
		}
	}
}
}

void FGameConfigFile::WriteCommentHeader (FileWriter *file) const
{
	file->Printf ("# This file was generated by " GAMENAME " %s\n", GetVersionString());
}

void FGameConfigFile::DoAutoloadSetup (/*FIWadManager *iwad_man*/)
{
	// Create auto-load sections, so users know what's available.
	// Note that this totem pole is the reverse of the order that
	// they will appear in the file.

	double last = 0;
	if (SetSection ("LastRun"))
	{
		const char *lastver = GetValueForKey ("Version");
		if (lastver != NULL) last = atof(lastver);
		isInitialized = true;
	}

	static constexpr const char* gamefilters[] = {
		"Blood",
		"Blood.Blood",
		"Blood.Cryptic",
		"Duke"
		"Duke.Duke"
		"Duke.Duke.13",
		"Duke.Duke.15",
		"Duke.DukeDC"
		"Duke.DukeDC.13",
		"Duke.DukeDC.15",
		"Duke.NWinter",
		"Duke.PParadise",
		"Duke.Vacation"
		"Duke.Vacation.13",
		"Duke.Vacation.15",
		"Duke.WorldTour",
		"Duke.Zone"
		"Duke.Zone.13",
		"Duke.Zone.15",
		"Exhumed"
		"Exhumed.Exhumed",
		"Exhumed.Powerslave",
		"Nam"
		"Nam.Nam",
		"Nam.Napalm",
		"Redneck"
		"Redneck.Redneck",
		"Redneck.RidesAgain",
		"Redneck.Route66",
		"ShadowWarrior"
		"ShadowWarrior.ShadowWarrior",
		"ShadowWarrior.TwinDragon",
		"ShadowWarrior.Wanton",
		"WW2GI"
		"WW2GI.Platoon",
		"WW2GI.WW2GI",
	};

	for (const auto& gamefilter : gamefilters)
	{
		CreateSectionAtStart((FString(gamefilter) + ".Autoload").GetChars());
		CreateStandardAutoExec((FString(gamefilter) + ".Autoexec").GetChars(), true);
	}

	// Move search paths back to the top.
	MoveSectionToStart("SoundfontSearch.Directories");
	MoveSectionToStart("FileSearch.Directories");
	MoveSectionToStart("IWADSearch.Directories");

	SetSectionNote("Duke.Autoexec",
		"# Files to automatically execute when running the corresponding game.\n"
		"# Each file should be on its own line, preceded by Path=\n\n");
	SetSectionNote("Global.Autoload",
		"# Files to always load. These are loaded after the game data but before\n"
		"# any files added with -file. Place each file on its own line, preceded\n"
		"# by Path=\n");
	SetSectionNote("Duke.Autoload",
		"# Files to automatically load depending on the game you are playing.\n"
		"# You may have have files that are loaded for all similar games and\n"
		"# files that are only loaded for particular games. For example, any\n"
		"# files listed under 'Duke.Autoload' will be loaded for any version of Duke 3D,\n"
		"# but files listed under 'Duke.Vacation.Autoload' will only load when you are\n"
		"# playing a Duke Caribbean Vacation-based game (Vaca 1.3, 1.5, etc), and files\n"
		"# listed under 'Duke.Vacation.15.Autoload' only when playing Duke Carribean Vacation 1.5.\n\n");
}

void FGameConfigFile::DoGlobalSetup ()
{
#ifdef HAVE_NRI
	NRISettingsProfileSuppressApplyScope suppressProfileApply;
#endif
	if (SetSection ("GlobalSettings.Unknown"))
	{
		ReadCVars (CVAR_GLOBALCONFIG);
	}
	if (SetSection ("GlobalSettings"))
	{
		ReadCVars (CVAR_GLOBALCONFIG);
	}
	if (auto var = FindCVar("nri_dred", nullptr))
	{
		// Avoid carrying forward the prior bad shipped default from the user config.
		var->SetGenericRep(false, CVAR_Bool);
	}
	if (auto var = FindCVar("nri_apivalidation", nullptr))
	{
		// Avoid carrying forward the prior bad shipped default from the user config.
		var->SetGenericRep(false, CVAR_Bool);
	}
	// These CVars affect NRI device creation, before normal + commands execute.
	// Apply explicit overrides after the legacy cleanup above. If startup recovery
	// applies Safe Mode later, it reapplies only these explicitly requested diagnostics.
	ApplyEarlyNriDiagnosticOverrides();
	double last = 0;
	if (SetSection ("LastRun"))
	{
		const char *lastver = GetValueForKey ("Version");
		if (lastver != NULL)
		{
			auto setFloatCVar = [](const char* name, float value)
			{
				auto var = FindCVar(name, nullptr);
				if (var != nullptr)
				{
					UCVarValue v;
					v.Float = value;
					var->SetGenericRep(v, CVAR_Float);
				}
			};
			last = atof (lastver);
			if (last < 2)
			{
				auto var = FindCVar("mod_dumb_mastervolume", nullptr);
				if (var != nullptr)
				{
					UCVarValue v = var->GetGenericRep(CVAR_Float);
					v.Float /= 4.f;
					if (v.Float < 1.f) v.Float = 1.f;
					var->SetGenericRep(v, CVAR_Float);
				}
			}
			if (last < 3)
			{
				auto var = FindCVar("hud_size", nullptr);
				if (var != nullptr)
				{
					UCVarValue v = var->GetGenericRep(CVAR_Int);
					if(v.Int == Hud_Althud) v.Int = Hud_Nothing;
					var->SetGenericRep(v, CVAR_Int);
				}
			}
			if (last < 4)
			{
				auto var = FindCVar("cl_savedir", nullptr);
				auto var2 = FindCVar("save_dir", nullptr);
				if (var != nullptr && var2 != nullptr)
				{
					UCVarValue v = var->GetGenericRep(CVAR_String);
					UCVarValue v2 = var2->GetGenericRep(CVAR_String);
					if (*v.String != 0 && *v2.String == 0)
					{
						var2->SetGenericRep(v, CVAR_String);
					}
				}
			}
			if (last < 5)
			{
				auto var = FindCVar("nri_ptsectorlightmultiplier", nullptr);
				if (var != nullptr)
				{
					UCVarValue v;
					v.Float = 0.35f;
					var->SetGenericRep(v, CVAR_Float);
				}
			}
			if (last < 6)
			{
				setFloatCVar("nri_ptbaseambient", 0.07f);
				setFloatCVar("nri_ptmetalambient", 0.03f);
				setFloatCVar("nri_ptsectorlightmultiplier", 0.0f);
				setFloatCVar("nri_ptemissiveminpower", 0.0f);
				setFloatCVar("nri_ptemissiveminsurface", 0.0f);
				setFloatCVar("nri_ptsectoremissionsignalstrength", 4.0f);
				setFloatCVar("nri_ptsectoremissionresponsemin", 0.0f);
				setFloatCVar("nri_ptsectoremissionresponsemax", 2.0f);
				setFloatCVar("nri_ptsectoremissionlightmin", 0.0f);
				setFloatCVar("nri_ptsectoremissionlightmax", 1.0f);
				setFloatCVar("nri_ptsectoremissionreachmin", 0.0f);
				setFloatCVar("nri_ptsectoremissionreachmax", 1.6f);
				setFloatCVar("nri_ptsectoremissionmaterialmin", 0.0f);
				setFloatCVar("nri_ptsectoremissionmaterialmax", 1.0f);
			}
			if (last < 7)
			{
				auto var = FindCVar("nri_nrddenoiser", nullptr);
				if (var != nullptr && var->GetGenericRep(CVAR_Int).Int == 0)
				{
					UCVarValue v;
					v.Int = 1;
					var->SetGenericRep(v, CVAR_Int);
				}
			}
			if (last < 8)
			{
				auto migrateIntCVar = [](const char* name, int oldValue, int newValue)
				{
					auto var = FindCVar(name, nullptr);
					if (var != nullptr && var->GetGenericRep(CVAR_Int).Int == oldValue)
					{
						UCVarValue v;
						v.Int = newValue;
						var->SetGenericRep(v, CVAR_Int);
					}
				};
				migrateIntCVar("nri_ptlightbounces", 4, 2);
				migrateIntCVar("nri_ptmirrorbounces", 8, 2);
				migrateIntCVar("nri_ptportaldepth", 6, 3);
				migrateIntCVar("nri_ptemissivesamples", 4, 1);
			}
			if (last < 9)
			{
				if (auto var = FindCVar("nri_ptsmoke", nullptr))
				{
					var->SetGenericRep(true, CVAR_Bool);
				}
			}
			if (last < 10)
			{
				if (auto var = FindCVar("nri_framegenprovider", nullptr))
				{
					UCVarValue value;
					value.Int = 1;
					var->SetGenericRep(value, CVAR_Int);
				}
			}
		}
	}
	if (last < 11)
	{
		// Adopt the approved smoke look once, including configs without a version.
		// Later user edits and explicit command-line overrides remain authoritative.
		for (const char* name : { "nri_ptsmokedensityscale", "nri_ptsmokelightmode" })
		{
			if (auto var = FindCVar(name, nullptr))
			{
				var->ResetToDefault();
			}
		}
	}
}


void FGameConfigFile::DoGameSetup (const char *gamename)
{
	const char *key;
	const char *value;

	sublen = countof(section) - 1 - mysnprintf (section, countof(section), "%s.", gamename);
	subsection = section + countof(section) - sublen - 1;
	section[countof(section) - 1] = '\0';

	strncpy (subsection, "UnknownConsoleVariables", sublen);
	if (SetSection (section))
	{
		ReadCVars (0);
	}

	strncpy (subsection, "ConsoleVariables", sublen);
	if (SetSection (section))
	{
		ReadCVars (0);
	}

	// The NetServerInfo section will be read and override anything loaded
	// here when it's determined that a netgame is being played.
	strncpy (subsection, "LocalServerInfo", sublen);
	if (SetSection (section))
	{
		ReadCVars (0);
	}

	strncpy (subsection, "Player", sublen);
	if (SetSection (section))
	{
		ReadCVars (0);
	}
	strncpy(subsection, "ConsoleAliases", sublen);
	if (SetSection(section))
	{
		const char* name = NULL;
		while (NextInSection(key, value))
		{
			if (stricmp(key, "Name") == 0)
			{
				name = value;
			}
			else if (stricmp(key, "Command") == 0 && name != NULL)
			{
				C_SetAlias(name, value);
				name = NULL;
			}
		}
	}
}

// Moved from DoGameSetup so that it can happen after wads are loaded
void FGameConfigFile::DoKeySetup(const char *gamename)
{
	static const struct { const char *label; FKeyBindings *bindings; } binders[] =
	{
		{ "Bindings", &Bindings },
		{ "DoubleBindings", &DoubleBindings },
		{ "AutomapBindings", &AutomapBindings },
		{ NULL, NULL }
	};
	const char *key, *value;

	sublen = countof(section) - 1 - mysnprintf(section, countof(section), "%s.", gamename);
	subsection = section + countof(section) - sublen - 1;
	section[countof(section) - 1] = '\0';

	C_SetDefaultBindings ();

	for (int i = 0; binders[i].label != NULL; ++i)
	{
		strncpy(subsection, binders[i].label, sublen);
		if (SetSection(section))
		{
			FKeyBindings *bindings = binders[i].bindings;
			bindings->UnbindAll();
			while (NextInSection(key, value))
			{
				bindings->DoBind(key, value);
			}
		}
	}
	OkayToWrite = true;
}

void FGameConfigFile::ReadNetVars ()
{
	strncpy (subsection, "NetServerInfo", sublen);
	if (SetSection (section))
	{
		ReadCVars (0);
	}
}

// Read cvars from a cvar section of the ini. Flags are the flags to give
// to newly-created cvars that were not already defined.
void FGameConfigFile::ReadCVars (uint32_t flags)
{
	const char *key, *value;
	FBaseCVar *cvar;
	UCVarValue val;

	flags |= CVAR_ARCHIVE|CVAR_UNSETTABLE|CVAR_AUTO;
	while (NextInSection (key, value))
	{
		// A saved experimental budget can override the full-shadow default even
		// though this CVar is session-only. Keep overrides in console/exec commands.
		if (stricmp(key, "nri_ptanalyticshadowbudget") == 0)
		{
			continue;
		}
		// Session-only declarations do not prevent old INI entries from loading.
		// Skip just the reviewed CPU experiments; preserve explicit session values.
		if (nri_config::IsSessionOnlyCpuControl(key)) continue;
		cvar = FindCVar (key, NULL);
		if (cvar == NULL)
		{
			cvar = new FStringCVar (key, NULL, flags);
		}
		val.String = const_cast<char *>(value);
		cvar->SetGenericRep (val, CVAR_String);
	}
	// Remove obsolete entries after iteration so the next config save drops them.
	while (GetValueForKey("nri_ptanalyticshadowbudget") != nullptr)
	{
		ClearKey("nri_ptanalyticshadowbudget");
	}
	for (const char* name : nri_config::SessionOnlyCpuControls)
	{
		while (GetValueForKey(name) != nullptr) ClearKey(name);
	}
}

void FGameConfigFile::ArchiveGameData (const char *gamename)
{
	char section[32*3], *subsection;

	sublen = countof(section) - 1 - mysnprintf (section, countof(section), "%s.", gamename);
	subsection = section + countof(section) - 1 - sublen;

	strncpy (subsection, "Player", sublen);
	SetSection (section, true);
	ClearCurrentSection ();
	C_ArchiveCVars (this, CVAR_ARCHIVE|CVAR_USERINFO);

	strncpy (subsection, "ConsoleVariables", sublen);
	SetSection (section, true);
	ClearCurrentSection ();
	C_ArchiveCVars (this, CVAR_ARCHIVE);

	strncpy(subsection, "VideoSettings", sublen);
	SetSection(section, true);
	ClearCurrentSection();
	C_ArchiveCVars(this, CVAR_ARCHIVE|CVAR_VIDEOCONFIG);

#if 0
	// Do not overwrite the serverinfo section if playing a netgame, and
	// this machine was not the initial host.
	if (!netgame || consoleplayer == 0)
	{
		strncpy (subsection, netgame ? "NetServerInfo" : "LocalServerInfo", sublen);
		SetSection (section, true);
		ClearCurrentSection ();
		C_ArchiveCVars (this, CVAR_ARCHIVE|CVAR_SERVERINFO);
	}
#endif

	strncpy (subsection, "UnknownConsoleVariables", sublen);
	SetSection (section, true);
	ClearCurrentSection ();
	C_ArchiveCVars (this, CVAR_ARCHIVE|CVAR_AUTO);

	strncpy (subsection, "ConsoleAliases", sublen);
	SetSection (section, true);
	ClearCurrentSection ();
	C_ArchiveAliases (this);

	//M_SaveCustomKeys (this, section, subsection, sublen);

	strcpy (subsection, "Bindings");
	SetSection (section, true);
	Bindings.ArchiveBindings (this);

	strncpy (subsection, "DoubleBindings", sublen);
	SetSection (section, true);
	DoubleBindings.ArchiveBindings (this);

	strncpy (subsection, "AutomapBindings", sublen);
	SetSection (section, true);
	AutomapBindings.ArchiveBindings (this);
}

void FGameConfigFile::ArchiveGlobalData ()
{
	SetSection ("LastRun", true);
	ClearCurrentSection ();
	SetValueForKey ("Version", LASTRUNVERSION);

	SetSection ("GlobalSettings", true);
	ClearCurrentSection ();
	C_ArchiveCVars (this, CVAR_ARCHIVE|CVAR_GLOBALCONFIG);

	SetSection ("GlobalSettings.Unknown", true);
	ClearCurrentSection ();
	C_ArchiveCVars (this, CVAR_ARCHIVE|CVAR_GLOBALCONFIG|CVAR_AUTO);
}

FString FGameConfigFile::GetConfigPath (bool tryProg)
{
	const char *pathval;

	pathval = Args->CheckValue ("-config");
	if (pathval != NULL)
	{
		return FString(pathval);
	}
	return M_GetConfigPath(tryProg);
}

void FGameConfigFile::CreateStandardAutoExec(const char *section, bool start)
{
	if (!SetSection(section))
	{
		FString path = M_GetAutoexecPath();
		SetSection (section, true);
		SetValueForKey ("Path", path.GetChars());
	}
	if (start)
	{
		MoveSectionToStart(section);
	}
}

void FGameConfigFile::AddAutoexec (FArgs *list, const char *game)
{
	char section[64];
	const char *key;
	const char *value;

	snprintf (section, countof(section), "%s.AutoExec", game);

	// If <game>.AutoLoad section does not exist, create it
	// with a default autoexec.cfg file present.
	CreateStandardAutoExec(section, false);
	// Run any files listed in the <game>.AutoLoad section
	if (!SectionIsEmpty())
	{
		while (NextInSection (key, value))
		{
			if (stricmp (key, "Path") == 0 && *value != '\0')
			{
				FString expanded_path = ExpandEnvVars(value);
				if (FileExists(expanded_path))
				{
					list->AppendArg (ExpandEnvVars(value));
				}
			}
		}
	}
}

CCMD (whereisini)
{
	FString path = M_GetConfigPath(false);
	Printf ("%s\n", path.GetChars());
}

FGameConfigFile* GameConfig;
static FString GameName;

//==========================================================================
//
// D_MultiExec
//
//==========================================================================

FExecList *D_MultiExec (FArgs *list, FExecList *exec)
{
	for (int i = 0; i < list->NumArgs(); ++i)
	{
		exec = C_ParseExecFile(list->GetArg(i), exec);
	}
	return exec;
}

void G_LoadConfig()
{
	GameConfig = new FGameConfigFile();
	GameConfig->DoGlobalSetup();
}

void G_ReadConfig(const char* game)
{
	GameConfig->DoGameSetup(game);
	GameConfig->DoKeySetup(game);

	// Process automatically executed files
	FExecList *exec;
	FArgs *execFiles = new FArgs;
	if (!(Args->CheckParm("-noautoexec")))
		GameConfig->AddAutoexec(execFiles, game);
	exec = D_MultiExec(execFiles, NULL);
	delete execFiles;

	// Process .cfg files at the start of the command line.
	execFiles = Args->GatherFiles ("-exec");
	exec = D_MultiExec(execFiles, exec);
	delete execFiles;

	// [RH] process all + commands on the command line
	exec = C_ParseCmdLineParams(exec);

	// Actually exec command line commands and exec files.
#ifdef HAVE_NRI
	NRISnapshotSettingsProfileBeforeStartupExec();
#endif
	if (exec != NULL)
	{
		exec->ExecCommands();
		delete exec;
		exec = NULL;
	}

	FBaseCVar::EnableCallbacks();
	GameName = game;
}

void G_SaveConfig()
{
	if (!GameConfig) return;
	GameConfig->ArchiveGlobalData();
	GameConfig->ArchiveGameData(GameName.GetChars());
	GameConfig->WriteConfigFile();
	delete GameConfig;
	GameConfig = nullptr;
}
