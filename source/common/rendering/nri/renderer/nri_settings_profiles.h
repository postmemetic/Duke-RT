#pragma once

struct NRISettingsCapabilities;

struct NRISettingsProfileSuppressApplyScope
{
	NRISettingsProfileSuppressApplyScope();
	~NRISettingsProfileSuppressApplyScope();
	NRISettingsProfileSuppressApplyScope(const NRISettingsProfileSuppressApplyScope&) = delete;
	NRISettingsProfileSuppressApplyScope& operator=(const NRISettingsProfileSuppressApplyScope&) = delete;
};

void NRIApplySafeSettingsProfileForRecovery();
void NRIInitializeSettingsDefaults(const NRISettingsCapabilities& capabilities);
void NRIReconcileSettingsProfileAvailability(const NRISettingsCapabilities& capabilities);
void NRISnapshotSettingsProfileBeforeStartupExec();
