// CALibSort: sorts 70Ge NRF data (clovers + CeBr module) into calibrated 2D spectra, using the CALib library.
// See ../README.md for the output file layout and the processing order.
// Build:  make            (from SortCodes/)
// Run:    SortCodes/bin/CALibSort -c SortCodes/config/70Ge.toml -o out.root data/trees/70Ge_run001.CALib.tree.root
//         [-g gainshift.cags] [-x xtalk.caxt] [-t 15] [-n N]    (run from the experiment directory: config paths are relative to it)

// Standard C++ includes
#include <algorithm>
#include <array>
#include <stdexcept>
#include <string>
#include <vector>

// ROOT includes
#include <TFile.h>
#include <TH2D.h>

// CALib includes
#include "CALib.hpp"

/* #region Constants, histograms and lookup tables --------------------------------------------------------- */

constexpr double kMaxEnergy    = 10000.0; // keV
constexpr double kEnergyPerBin = 0.5;     // keV
constexpr double kMaxTime      = 1000.0;  // ns
constexpr double kTimePerBin   = 1.0;     // ns
constexpr int    kDAQBins      = 1 << 16; // DAQ module's ADC bins (16-bit)
constexpr int    kChannels     = 16;      // Channels per MDPP-16
constexpr int    kClovers      = 4;       // Clovers per module

// Module slots: every module listed here gets its own output directory and histogram set. Names must match the
// [[module]] names in the config. Every detector in the config must sit on one of these modules (checked in main()).
const size_t                             kNModules = 3;
const std::array<std::string, kNModules> kModules  = {"clover_cross", "clover_back", "cebr_all"};
const std::array<std::string, kNModules> kTitles   = {"Clover Cross", "Clover Back", "CeBr Module"};

// Histogram names inside each module directory. Shared by the booking code and LabelYAxes() so they cannot drift apart.
// The y-axis of the "channel" histograms is the channel on the module (0-15); that of sum/addback is the clover (0-3).
const char* const kChannelADCName  = "channelADC";
const char* const kChannelTimeName = "channelT";
const char* const kChannelEName    = "channelE";
const char* const kSumEName        = "sumE";
const char* const kAddbackEName    = "addbackE";

// Histogram handles, indexed by module slot. A handle is just an index into the sorter's histogram manager; the
// actual (per-thread) histograms only exist during Sort(), and tasks fill them through event->Fill(handle, ...).
std::array<TCAHistogramHandle<TH2D>, kNModules> hChR, hChE, hChT, hSum, hAbE;

// Lookup tables indexed by CALib detector ID (the detector's position in the config), filled once in main() and
// only read by the tasks (so they are safe to share between threads):
//   gSlot[d]   = index into kModules of the module the detector sits on
//   gClover[d] = clover position on that module (first channel / 4), or -1 if the detector is not a clover (CeBr)
std::vector<int> gSlot, gClover;

// Y-axis bin labels per module slot ("<index>: <name>"), written onto the merged histograms after the sort
std::array<std::array<std::string, kChannels>, kNModules> gChannelLabels;
std::array<std::array<std::string, kClovers>, kNModules>  gCloverLabels;

/* #endregion */

/* #region Tasks ------------------------------------------------------------------------------------------- */

// [kBuild, after BuildChannelHits] Raw ADC, time and calibrated energy of every channel, plus the per-clover crystal
// sum (every crystal hit of a clover, without add-back). Runs before the crosstalk correction, so these spectra are
// uncorrected.
void FillSinglesSpectra(TCAEvent* event)
{
    for (size_t d = 0; d < gSlot.size(); d++) // d = detector ID; GetChannelHits(d) are that detector's hits in this event
    {
        const int slot = gSlot[d];
        for (const auto& hit : event->GetChannelHits(d))
        {
            event->Fill(hChR[slot], hit.fRaw, static_cast<double>(hit.fChannel->GetChannelIndex()));
            event->Fill(hChE[slot], hit.fEnergy, static_cast<double>(hit.fChannel->GetChannelIndex()));
            event->Fill(hChT[slot], hit.fTime, static_cast<double>(hit.fChannel->GetChannelIndex()));
            if (gClover[d] >= 0) event->Fill(hSum[slot], hit.fEnergy, static_cast<double>(gClover[d])); // clovers only
        }
    }
}

// [kFill] Add-back energy per clover. CalcAddbackEnergies also turns every CeBr hit into a detector hit (a
// single-channel detector is its own "add-back"); those are skipped here, so the CeBr addbackE stays empty.
void FillAddBackSpectra(TCAEvent* event)
{
    for (const auto& hit : event->GetDetectorHits())
    {
        const size_t d = hit.fDetector->GetDetectorID();
        if (gClover[d] >= 0) event->Fill(hAbE[gSlot[d]], hit.fEnergy, static_cast<double>(gClover[d]));
    }
}

// Opens the sorted output file and gives the y-axis of every module histogram readable bin labels. Done on the
// merged histograms (not before the sort) because ROOT merges labelled axes by label, not by bin number.
void LabelYAxes(const std::string& outputFile)
{
    std::unique_ptr<TFile> file(TFile::Open(outputFile.c_str(), "UPDATE"));
    if (!file || file->IsZombie()) throw std::runtime_error("[ERROR] Cannot reopen output file " + outputFile + " to label histograms");

    // Labels the y-axis of <dir>/<name> (bin i + 1 gets labels[i], ROOT bins start at 1) and overwrites it in place,
    // so the file keeps a single cycle of each histogram.
    auto label = [&](const std::string& dir, const char* name, const auto& labels) {
        TDirectory* d = file->GetDirectory(dir.c_str());
        TH2D*       h = d ? d->Get<TH2D>(name) : nullptr;
        if (!h)
        {
            printf("[WARNING] %s/%s not found in %s: not labelled\n", dir.c_str(), name, outputFile.c_str());
            return;
        }
        for (size_t i = 0; i < labels.size(); i++) h->GetYaxis()->SetBinLabel(static_cast<int>(i) + 1, labels[i].c_str());
        d->cd();
        h->Write("", TObject::kOverwrite);
    };

    for (size_t m = 0; m < kNModules; m++)
    {
        for (const char* name : {kChannelADCName, kChannelTimeName, kChannelEName}) label(kModules[m], name, gChannelLabels[m]);
        for (const char* name : {kSumEName, kAddbackEName}) label(kModules[m], name, gCloverLabels[m]);
    }
    file->Close();
}

/* #endregion */

int main(int argc, char* argv[])
{
    auto args = CAUtilities::ParseArguments(argc, argv);
    CAUtilities::PrintConfiguration(args);

    // --- Experiment ---
    // Reads the modules/detectors from the TOML config, then the gain match, energy calibrations and crosstalk
    // matrices (command-line files override the ones named in the config).
    TCAExperiment experiment(args.configFile);
    experiment.LoadCalibrations(args.gainMatchFile, args.calibrationDir, args.xtalkFile);

    // --- Detector lookup tables and y-axis labels ---
    // Default labels: bins without a detector keep just their number.
    for (size_t m = 0; m < kNModules; m++)
    {
        for (int i = 0; i < kChannels; i++) gChannelLabels[m][i] = std::to_string(i);
        for (int i = 0; i < kClovers; i++) gCloverLabels[m][i] = std::to_string(i);
    }
    gSlot.assign(experiment.GetNDetectors(), -1);
    gClover.assign(experiment.GetNDetectors(), -1);
    for (const auto& detector : experiment.GetDetectors())
    {
        // The detector's module is taken from its first channel; `it - kModules.begin()` is the module slot.
        const auto* channel = detector->GetChannel(0);
        const auto  it      = std::find(kModules.begin(), kModules.end(), channel->GetModule()->GetName());
        if (it == kModules.end()) throw std::runtime_error(Form("Detector %s is present but its module %s is not in the module list", detector->GetName(), channel->GetModule()->GetName()));
        gSlot[detector->GetDetectorID()] = static_cast<int>(it - kModules.begin());

        // Channel labels: "<channel>: <detector>" or, for multi-crystal detectors, "<channel>: <detector>E<crystal>"
        // (crystal = 1-based position in the config's `channels` list, matching the calibration file names, e.g. C3E1).
        // Each channel is looked up on its own module, in case a detector spans modules.
        for (size_t k = 0; k < detector->GetNChannels(); k++)
        {
            const auto* ch = detector->GetChannel(k);
            const auto  mt = std::find(kModules.begin(), kModules.end(), ch->GetModule()->GetName());
            if (mt == kModules.end() || ch->GetChannelIndex() >= static_cast<size_t>(kChannels)) continue;
            gChannelLabels[mt - kModules.begin()][ch->GetChannelIndex()] =
                detector->GetNChannels() > 1 ? Form("%zu: %sE%zu", ch->GetChannelIndex(), detector->GetName(), k + 1) : Form("%zu: %s", ch->GetChannelIndex(), detector->GetName());
        }

        // Clover position on the module = first channel / 4, which is how TylerSort numbers the clovers
        // (channels 0-3 -> 0, 4-7 -> 1, ...). Non-clovers keep gClover = -1 and are left out of sumE/addbackE.
        if (!detector->IsType("clover")) continue;
        gClover[detector->GetDetectorID()] = static_cast<int>(channel->GetChannelIndex() / 4);
        if (gClover[detector->GetDetectorID()] < kClovers)
            gCloverLabels[it - kModules.begin()][gClover[detector->GetDetectorID()]] = Form("%d: %s", gClover[detector->GetDetectorID()], detector->GetName());
    }

    // The crosstalk task is only enabled if a crosstalk matrix was loaded for at least one detector.
    const auto& detectors    = experiment.GetDetectors();
    const bool  hasCrosstalk = std::any_of(detectors.begin(), detectors.end(), [](const auto& det) { return det->HasHitCorrection(); });

    // --- Sorter ---
    TCASorter sorter(&experiment);
    sorter.Configure(args); // threads, -n, and listfile conversion options (--tree-dir, --reconvert, --convert-only)

    // --- Histograms ---
    // Declared here, built by Sort(). Add<TH2D>(directory, name, title, nbinsx, xlow, xup, nbinsy, ylow, yup); the
    // title string is "title;x-axis;y-axis;z-axis". y bins are [i, i + 1), so filling with y = i lands in bin i + 1.
    auto& hm = sorter.GetHistogramManager();
    for (size_t m = 0; m < kModules.size(); m++)
    {
        const char* dir = kModules[m].c_str();
        const char* t   = kTitles[m].c_str();
        hChR[m]         = hm.Add<TH2D>(dir, kChannelADCName, Form("%s Raw Energy;ADC (arb.);Channel;Counts/Bin", t), kDAQBins, 0.0, kDAQBins, kChannels, 0, kChannels);
        hChT[m]         = hm.Add<TH2D>(dir, kChannelTimeName, Form("%s Time;Time (ns);Channel;Counts/%.1f ns", t, kTimePerBin), kMaxTime / kTimePerBin, 0.0, kMaxTime, kChannels, 0, kChannels);
        hChE[m] = hm.Add<TH2D>(dir, kChannelEName, Form("%s Energy;Energy (keV);Channel;Counts/%.1f keV", t, kEnergyPerBin), kMaxEnergy / kEnergyPerBin, 0.0, kMaxEnergy, kChannels, 0, kChannels);
        hSum[m] =
            hm.Add<TH2D>(dir, kSumEName, Form("%s Energy (Detector Sum);Energy (keV);Detector;Counts/%.1f keV", t, kEnergyPerBin), kMaxEnergy / kEnergyPerBin, 0.0, kMaxEnergy, kClovers, 0, kClovers);
        hAbE[m] = hm.Add<TH2D>(dir, kAddbackEName, Form("%s Energy (Detector Addback);Energy (keV);Detector;Counts/%.1f keV", t, kEnergyPerBin), kMaxEnergy / kEnergyPerBin, 0.0, kMaxEnergy, kClovers,
                               0, kClovers);
    }

    // --- Tasks ---
    // Every event runs the tasks stage by stage (kBuild -> kCorrect -> kCompute -> kFilter -> kFill), in the order they were
    // added within a stage.
    sorter.AddTask("BuildChannelHits", CATasks::BuildChannelHits, TCATask::kBuild); // Build the channel hits from the raw data, before any corrections or add-back calculations.
    sorter.AddTask("FillSinglesSpectra", FillSinglesSpectra, TCATask::kBuild);      // before any crosstalk correction
    sorter.AddTask("ApplyCrosstalkCorrection", CATasks::ApplyDetectorCorrections, TCATask::kCorrect)
        .SetEnabled(hasCrosstalk); // Modifies the channel hits in-place, so FillSinglesSpectra must be before this task.
    sorter.AddTask("CalcAddbackEnergies", CATasks::CalcAddbackEnergies,
                   TCATask::kCompute);                                 // Compute add-back energies from the channel hits, after any crosstalk correction. Creates the detector hits in the event.
    sorter.AddTask("FillAddBack", FillAddBackSpectra, TCATask::kFill); // Fill the add-back spectra from the detector hits, after the add-back energies have been calculated.

    // Converts any listfiles, runs the event loop on all threads, merges the histograms and writes the output file.
    sorter.Sort(args.inputFiles, args.outputFile);
    if (!args.convertOnly) LabelYAxes(args.outputFile); // --convert-only writes no histograms
    return 0;
}
