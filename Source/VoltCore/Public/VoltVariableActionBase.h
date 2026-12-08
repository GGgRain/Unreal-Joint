//Copyright 2022~2024 DevGrain. All Rights Reserved.

#pragma once

#include "CoreMinimal.h"
#include "VoltVariableActionBase.generated.h"

/*
 * A class that defines the actual action for the variable for each slate types.
 * Override this class and define the action for your slate of the variable that this class will be used.
 */

class UVoltVariableBase;
class SWidget;

UCLASS()
class VOLTCORE_API UVoltVariableActionBase : public UObject
{
	
	GENERATED_BODY()
	
public:
	
	UVoltVariableActionBase() {}
	virtual ~UVoltVariableActionBase() {}

public:
	
	virtual bool CheckSupportWidget(TWeakPtr<SWidget> Slate);

public:

	virtual void ApplyVariable(UVoltVariableBase* Variable, TWeakPtr<SWidget> SlateToApply);

	/**
	 * Read the slate's current value into the variable: done once, when the variable is made for the slate, so the first animation
	 * starts from what the slate shows (not from the variable's default, as black for a color). Return false when the slate's value
	 * can't be read (the variable keeps its default).
	 */
	virtual bool CaptureVariable(UVoltVariableBase* Variable, TWeakPtr<SWidget> SlateToRead);
	
};
