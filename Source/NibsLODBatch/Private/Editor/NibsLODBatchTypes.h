#pragma once

#include "CoreMinimal.h"
#include "UObject/WeakObjectPtr.h"

#if WITH_EDITOR

class UStaticMesh;

/** F06 列表中的一行静态模型。 */
struct FNibsLODRow
{
	TWeakObjectPtr<UStaticMesh> Mesh;
	FString AssetPath;
	int32 LODCount = 0;
	TArray<int32> Triangles;
	int32 MaterialSlots = 0;
	bool bChecked = true;
	bool bEligible = true;
	FString Status;

	int32 GetLOD0Triangles() const
	{
		return Triangles.Num() > 0 ? Triangles[0] : 0;
	}
};

#endif // WITH_EDITOR
