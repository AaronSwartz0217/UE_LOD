#pragma once

#include "CoreMinimal.h"
#include "UObject/WeakObjectPtr.h"

#if WITH_EDITOR

class UStaticMesh;

/** T-06 列表中的一行静态模型。 */
struct FNibsLODRow
{
	TWeakObjectPtr<UStaticMesh> Mesh;
	FString AssetPath;
	int32 LODCount = 0;
	TArray<int32> Triangles;
	TArray<float> ScreenSizes;
	int32 MaterialSlots = 0;
	bool bChecked = true;
	bool bEligible = true;
	FString Status;

	// 贴图流送只读审计：只提示，不写任何贴图属性
	int32 TextureCount = 0;
	int32 TexNeverStream = 0;
	int32 TexNoMip = 0;
	int32 TexNonPow2 = 0;
	int32 TexVirtual = 0;
	FString TextureSummary;
	FString TextureTooltip;

	int32 GetLOD0Triangles() const
	{
		return Triangles.Num() > 0 ? Triangles[0] : 0;
	}

	FString ScreenSizesLabel() const
	{
		if (ScreenSizes.Num() == 0)
		{
			return TEXT("-");
		}
		TArray<FString> Parts;
		Parts.Reserve(ScreenSizes.Num());
		for (const float Size : ScreenSizes)
		{
			Parts.Add(FString::Printf(TEXT("%.2f"), Size));
		}
		return FString::Join(Parts, TEXT(" / "));
	}

	/** 屏幕尺寸必须严格单调递减且落在 (0,1]，否则组件的纹理流送数据会失真。 */
	bool HasValidScreenSizes() const
	{
		if (LODCount < 2)
		{
			return true;
		}
		if (ScreenSizes.Num() < LODCount)
		{
			return false;
		}
		for (int32 Index = 0; Index < LODCount; ++Index)
		{
			if (ScreenSizes[Index] <= 0.f || ScreenSizes[Index] > 1.001f)
			{
				return false;
			}
			if (Index > 0 && ScreenSizes[Index] >= ScreenSizes[Index - 1])
			{
				return false;
			}
		}
		return true;
	}

	bool HasTextureRisk() const
	{
		return TexNeverStream + TexNoMip + TexNonPow2 + TexVirtual > 0;
	}
};

#endif // WITH_EDITOR
