#include "nri_settings_profiles.h"
#include "../system/nri_profile_transition.h"
#include "nri_settings_profile_policy.h"
#include "nri_cvars.h"
#include "printf.h"

namespace
{
	constexpr const char* kMirrorWarning =
		"Warning: mirrors are currently bugged when ray reconstruction is not used.";
	constexpr const char* kMirrorMenuWarning =
		"Warning: Ray reconstruction is recommended due to visual bugs with other upscalers/denoisers";
	bool gSkipInitialProfileApply = true;
	bool gSetProfileIndexOnly = false;
	int gSuppressProfileApply = 0;
	int gPreviousProfile = kNRIHardwareRecommended;

	template<typename T>
	struct TrackedSetting
	{
		T value = {};
		bool isDefault = true;
	};

	template<typename T, typename CVarRef>
	TrackedSetting<T> CaptureSetting(CVarRef& cvar)
	{
		return { static_cast<T>(cvar), (cvar->GetFlags() & CVAR_ISDEFAULT) != 0 };
	}

	template<typename T>
	bool ChangedDuringExec(const TrackedSetting<T>& before, const TrackedSetting<T>& after)
	{
		return after.value != before.value || (before.isDefault && !after.isDefault);
	}

	template<typename T, typename CVarType>
	void RestoreIfChangedDuringExec(CVarType& cvar, const TrackedSetting<T>& before, const TrackedSetting<T>& after)
	{
		if (ChangedDuringExec(before, after))
			cvar = after.value;
	}

	struct StartupExecSettingsSnapshot
	{
		bool valid = false;
		TrackedSetting<int> profile = { kNRIHardwareRecommended, true };
		TrackedSetting<int> upscaler = {};
		TrackedSetting<int> postSharpen = {};
		TrackedSetting<int> upscalerMode = {};
		TrackedSetting<int> outputMode = {};
		TrackedSetting<bool> taa = {};
		TrackedSetting<bool> denoise = {};
		TrackedSetting<int> nrdDenoiser = { 1, true };
		TrackedSetting<bool> validation = {};
		TrackedSetting<bool> apiValidation = {};
		TrackedSetting<bool> dred = {};
		TrackedSetting<bool> framegen = {};
	};

	StartupExecSettingsSnapshot gStartupExecSnapshot;

	StartupExecSettingsSnapshot CaptureProfileControlledSettings()
	{
		StartupExecSettingsSnapshot snapshot;
		snapshot.valid = true;
		snapshot.profile = CaptureSetting<int>(nri_settingsprofile);
		snapshot.upscaler = CaptureSetting<int>(nri_upscaler);
		snapshot.postSharpen = CaptureSetting<int>(nri_postsharpen);
		snapshot.upscalerMode = CaptureSetting<int>(nri_upscalermode);
		snapshot.outputMode = CaptureSetting<int>(nri_ptoutputmode);
		snapshot.taa = CaptureSetting<bool>(nri_pttaa);
		snapshot.denoise = CaptureSetting<bool>(nri_denoise);
		snapshot.nrdDenoiser = CaptureSetting<int>(nri_nrddenoiser);
		snapshot.validation = CaptureSetting<bool>(nri_validation);
		snapshot.apiValidation = CaptureSetting<bool>(nri_apivalidation);
		snapshot.dred = CaptureSetting<bool>(nri_dred);
		snapshot.framegen = CaptureSetting<bool>(nri_framegen);
		return snapshot;
	}

	void SyncProfileWarning(const NRISettingsProfilePreset& preset)
	{
		nri_settingsprofilewarning = preset.mirrorWarning ? kMirrorMenuWarning : "";
	}

	void ApplyProfile(const NRISettingsProfilePlan& plan)
	{
		const auto& preset = plan.preset;
		if (NRIGetSettingsCapabilities().presentationKnown)
			nri_profile::Begin(preset.name);
		SyncProfileWarning(preset);
		nri_upscaler = preset.upscaler;
		nri_postsharpen = plan.nativeTemporalAA ? 1 : 0;
		nri_upscalermode = preset.upscalerMode;
		nri_ptoutputmode = preset.outputMode;
		nri_pttaa = plan.nativeTemporalAA;
		nri_denoise = preset.denoise;
		nri_nrddenoiser = 1; // RELAX
		nri_validation = false;
		nri_apivalidation = false;
		nri_dred = false;
		nri_framegen = false;
		Printf(PRINT_NOTIFY, "Applied settings profile: %s\n", preset.name);
		if (plan.sdrFallback)
			Printf(PRINT_NOTIFY, "HDR is unavailable on the current display; this profile is using SDR.\n");
		if (preset.mirrorWarning)
			Printf(PRINT_NOTIFY, "%s\n", kMirrorWarning);
	}

	void ApplyProfilePreservingStartupOverrides(const NRISettingsProfilePlan& plan, const StartupExecSettingsSnapshot& beforeExec, const StartupExecSettingsSnapshot& afterExec)
	{
		ApplyProfile(plan);
		RestoreIfChangedDuringExec(nri_upscaler, beforeExec.upscaler, afterExec.upscaler);
		RestoreIfChangedDuringExec(nri_postsharpen, beforeExec.postSharpen, afterExec.postSharpen);
		RestoreIfChangedDuringExec(nri_upscalermode, beforeExec.upscalerMode, afterExec.upscalerMode);
		RestoreIfChangedDuringExec(nri_ptoutputmode, beforeExec.outputMode, afterExec.outputMode);
		RestoreIfChangedDuringExec(nri_pttaa, beforeExec.taa, afterExec.taa);
		RestoreIfChangedDuringExec(nri_denoise, beforeExec.denoise, afterExec.denoise);
		RestoreIfChangedDuringExec(nri_nrddenoiser, beforeExec.nrdDenoiser, afterExec.nrdDenoiser);
		RestoreIfChangedDuringExec(nri_validation, beforeExec.validation, afterExec.validation);
		RestoreIfChangedDuringExec(nri_apivalidation, beforeExec.apiValidation, afterExec.apiValidation);
		RestoreIfChangedDuringExec(nri_dred, beforeExec.dred, afterExec.dred);
		RestoreIfChangedDuringExec(nri_framegen, beforeExec.framegen, afterExec.framegen);
	}
}

CVAR(String, nri_settingsprofilewarning, "Warning: Ray reconstruction is recommended due to visual bugs with other upscalers/denoisers", CVAR_GLOBALCONFIG)

CUSTOM_CVAR(Int, nri_settingsprofile, kNRIHardwareRecommended, CVAR_ARCHIVE | CVAR_GLOBALCONFIG)
{
	if (gSetProfileIndexOnly)
		return;
	const int index = NRIClampSettingsProfile(self);
	const auto plan = NRIBuildSettingsProfilePlan(NRIGetSettingsCapabilities(), index);
	if (!plan.unavailableReason.empty())
	{
		Printf(PRINT_NOTIFY, "%s\n", plan.unavailableReason.c_str());
		gSetProfileIndexOnly = true;
		self = gPreviousProfile;
		gSetProfileIndexOnly = false;
		return;
	}
	if ((int)self != index)
	{
		gSetProfileIndexOnly = true;
		self = index;
		gSetProfileIndexOnly = false;
	}
	gPreviousProfile = index;
	SyncProfileWarning(plan.preset);
	if (gSuppressProfileApply > 0)
		return;
	if (gSkipInitialProfileApply)
	{
		gSkipInitialProfileApply = false;
		const StartupExecSettingsSnapshot beforeExec = gStartupExecSnapshot;
		gStartupExecSnapshot = {};
		const StartupExecSettingsSnapshot afterExec = CaptureProfileControlledSettings();
		if (beforeExec.valid && ChangedDuringExec(beforeExec.profile, afterExec.profile))
		{
			ApplyProfilePreservingStartupOverrides(plan, beforeExec, afterExec);
			return;
		}
		// Command-line and autoexec settings are read after device creation.
		// Resolve any defaults that depend on their final provider as well.
		const auto caps = NRIGetSettingsCapabilities();
		if (caps.deviceKnown) NRIInitializeSettingsDefaults(caps);
		return;
	}
	// The complete plan is checked before touching any constituent setting.
	ApplyProfile(plan);
}

NRISettingsProfileSuppressApplyScope::NRISettingsProfileSuppressApplyScope()
{
	++gSuppressProfileApply;
}

NRISettingsProfileSuppressApplyScope::~NRISettingsProfileSuppressApplyScope()
{
	if (gSuppressProfileApply > 0)
		--gSuppressProfileApply;
}

void NRISnapshotSettingsProfileBeforeStartupExec()
{
	gStartupExecSnapshot = CaptureProfileControlledSettings();
}

void NRIInitializeSettingsDefaults(const NRISettingsCapabilities& capabilities)
{
	// Config, recovery and console writes clear CVAR_ISDEFAULT. The CVar default
	// setter fills missing values while retaining those explicit choices.
	auto plan = NRIBuildSettingsProfilePlan(capabilities, nri_settingsprofile);
	bool recommended = nri_settingsprofile == kNRIHardwareRecommended;
	if (!plan.unavailableReason.empty())
	{
		plan = NRIBuildSettingsProfilePlan(capabilities, kNRIHardwareRecommended);
		recommended = true;
	}
	const auto& preset = plan.preset;
	nri_upscaler->SetGenericRepDefault(preset.upscaler, CVAR_Int);
	// A saved provider from another GPU is reconciled by the settings runtime.
	int provider = nri_upscaler;
	if (!NRIEvaluateSettingAvailability(capabilities, "nri_upscaler", provider).empty())
		provider = capabilities.fsr ? 4 : 0;
	const bool native = recommended && provider <= 1;
	nri_upscalermode->SetGenericRepDefault(recommended ? NRIRecommendedUpscalerMode(capabilities, provider) : preset.upscalerMode, CVAR_Int);
	nri_ptoutputmode->SetGenericRepDefault(preset.outputMode, CVAR_Int);
	nri_denoise->SetGenericRepDefault(provider != 3, CVAR_Bool);
	nri_pttaa->SetGenericRepDefault(native, CVAR_Bool);
	nri_postsharpen->SetGenericRepDefault(native ? 1 : 0, CVAR_Int);
	nri_settingsprofilewarning = provider == 3 ? "" : kMirrorMenuWarning;
}

void NRIReconcileSettingsProfileAvailability(const NRISettingsCapabilities& capabilities)
{
	const auto plan = NRIBuildSettingsProfilePlan(capabilities, nri_settingsprofile);
	if (plan.unavailableReason.empty())
		return;
	Printf(PRINT_NOTIFY, "%s The saved profile selection has been cleared; supported individual settings are retained.\n",
		plan.unavailableReason.c_str());
	gSetProfileIndexOnly = true;
	nri_settingsprofile = 0;
	gSetProfileIndexOnly = false;
	gPreviousProfile = 0;
	SyncProfileWarning(kNRISettingsProfilePresets[0]);
}

void NRIApplySafeSettingsProfileForRecovery()
{
	gSetProfileIndexOnly = true;
	nri_settingsprofile = 0;
	gSetProfileIndexOnly = false;
	gPreviousProfile = 0;
	ApplyProfile(NRIBuildSettingsProfilePlan(NRIGetSettingsCapabilities(), 0));
}
