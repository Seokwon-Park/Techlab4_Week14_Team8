#include "EnginePCH.h"
#include "AimOffsetBlendSpace.h"

#include <cmath>

UAimOffsetBlendSpace::UAimOffsetBlendSpace()
{
	SetAxis(0, { "Yaw", -90.0f, 90.0f, 4, true });
	SetAxis(1, { "Pitch", -90.0f, 90.0f, 4, true });
}

UAnimSequence* UAimOffsetBlendSpace::GetBasePose() const
{
	if (BasePose)
		return BasePose;
	for (const FBlendSample& Sample : GetSampleData())
		if (std::fabs(Sample.SampleValue.X) < 1e-3f && std::fabs(Sample.SampleValue.Y) < 1e-3f)
			return Sample.Animation;
	return nullptr;
}

void UAimOffsetBlendSpace::Serialize(FStructuredArchive::FRecord Record)
{
	Super::Serialize(Record);

	FArchive& Ar = Record.GetUnderlyingArchive();
	if (Ar.IsError())
		return;

	UObject* Base = Ar.IsLoading() ? nullptr : BasePose;
	UObject* Preview = Ar.IsLoading() ? nullptr : PreviewBasePose;
	Record << SA_VALUE("BasePose", Base);
	Record << SA_VALUE("PreviewBasePose", Preview);
	if (Ar.IsLoading())
	{
		BasePose = static_cast<UAnimSequence*>(Base);
		PreviewBasePose = static_cast<UAnimSequence*>(Preview);
	}
}
