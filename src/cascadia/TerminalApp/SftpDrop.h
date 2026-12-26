// Copyright (c) Microsoft Corporation.
// Licensed under the MIT license.

#pragma once

#include <filesystem>
#include <vector>

namespace TerminalConnections
{
    inline constexpr size_t MaxWaitingTransfers = 64;
    enum class DropResult { Ready, Full, Invalid };

    inline DropResult validateDrop(size_t waiting, const std::vector<std::filesystem::path>& paths)
    {
        if (waiting > MaxWaitingTransfers || paths.size() > MaxWaitingTransfers - waiting)
        {
            return DropResult::Full;
        }
        for (const auto& path : paths)
        {
            if (!path.is_absolute() || !path.has_filename())
            {
                return DropResult::Invalid;
            }
        }
        return paths.empty() ? DropResult::Invalid : DropResult::Ready;
    }
}
