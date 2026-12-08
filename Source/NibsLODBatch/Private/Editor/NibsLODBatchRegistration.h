#pragma once

#include "CoreMinimal.h"

#if WITH_EDITOR

namespace NibsLODBatch
{
	/** 注册 T-06 停靠标签页 + Tools 菜单入口。 */
	void RegisterPanel();

	/** 反注册，避免菜单指向已卸载的代码。 */
	void UnregisterPanel();
}

#endif // WITH_EDITOR
