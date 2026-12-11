//Copyright 2022~2024 DevGrain. All Rights Reserved.

#include "Settings/JointRuntimeSettings.h"

UJointRuntimeSettings::UJointRuntimeSettings()
{
}

const UJointRuntimeSettings* UJointRuntimeSettings::Get()
{
	return GetDefault<UJointRuntimeSettings>();
}

FName UJointRuntimeSettings::GetCategoryName() const
{
	return TEXT("Plugins");
}

FName UJointRuntimeSettings::GetSectionName() const
{
	return TEXT("JointRuntime");
}
