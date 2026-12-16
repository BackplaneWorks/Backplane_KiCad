// SPDX-License-Identifier: GPL-3.0-or-later
#pragma once
#include <string>

namespace MULTIBOARD
{
// The project manager owns both editors. Keep its implementation out of the PCB kiface.
class MB_EDITOR
{
public:
    virtual ~MB_EDITOR() = default;
    virtual std::string CurrentSource() const = 0;
    virtual bool HasUnsavedChanges() const = 0;
    virtual bool ReloadSavedSource() = 0;
};
}
