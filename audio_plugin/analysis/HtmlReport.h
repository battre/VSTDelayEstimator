/*
 *  Copyright (C) 2026 Dominic Battré
 *
 *  This program is free software: you can redistribute it and/or modify
 *  it under the terms of the GNU General Public License as published by
 *  the Free Software Foundation, either version 3 of the License, or
 *  (at your option) any later version.
 *
 *  This program is distributed in the hope that it will be useful,
 *  but WITHOUT ANY WARRANTY; without even the implied warranty of
 *  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 *  GNU General Public License for more details.
 *
 *  You should have received a copy of the GNU General Public License
 *  along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */
#pragma once

#include <string>

#include <juce_core/juce_core.h>

#include "../project/Project.h"

namespace vstdelayest::analysis
{

/** Options controlling HTML report generation. */
struct HtmlReportOptions
{
    /** Optional page-level detector overrides (empty = use each
     *  articulation's saved detector preference). */
    std::string shortDetectorOverride;
    std::string legatoDetectorOverride;
    std::string sustainDetectorOverride;
};

/** Outcome of writing an HTML report to disk. */
struct HtmlReportResult
{
    bool         ok { false };
    juce::File   outputFile;
    int          articulationRowCount { 0 };
    int          totalCellsIncluded   { 0 };
    juce::String errorMessage;
};

/** Build a complete, self-contained HTML report string (inline CSS + inline
 *  SVG charts + collapsible per-articulation drilldowns) for @a project
 *  using the measured cells in @a runDir. */
[[nodiscard]] juce::String generateHtmlReport (
    const project::Project&  project,
    const juce::File&        runDir,
    const HtmlReportOptions& opts = {});

/** Generate and atomically write a self-contained HTML report to @a outputFile. */
[[nodiscard]] HtmlReportResult writeHtmlReport (
    const project::Project&  project,
    const juce::File&        runDir,
    const juce::File&        outputFile,
    const HtmlReportOptions& opts = {});

}  // namespace vstdelayest::analysis
