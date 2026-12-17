// CALibSort: sorts 70Ge NRF data (every DAQ module: clovers, pos_sig and CeBr) into calibrated 2D spectra, using the CALib library.
// See ../README.md for the output file layout and the processing order.
// Build:  make            (from SortCodes/)
// Run:    SortCodes/bin/CALibSort -c SortCodes/config/70Ge.toml -o out.root data/trees/70Ge_run001.CALib.tree.root
//         [-g gainshift.cags] [-x xtalk.caxt] [-t 15] [-n N]    (run from the experiment directory: config paths are relative to it)

// Standard C++ includes
#include <algorithm>
#include <map>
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
constexpr int    kClovers      = 4;       // Clover positions per module (4 channels each)

// Histogram titles per module; a module not listed here is titled with its config name.
const std::map<std::string, std::string> kTitles = {
    {"clover_cross", "Clover Cross"}, {"clover_back", "Clover Back"}, {"cebr_all", "CeBr Module"}, {"pos_sig", "Pos Sig Module"}};

// The histograms of one module, in directory <module name>/. A handle is just an index into the sorter's histogram
// manager; the actual (per-thread) histograms only exist during Sort(), and tasks fill them through event->Fill().
// y-axis: channel on the module for the channel* histograms, clover position (first channel / 4) for sumE/addbackE.
struct ModuleHistograms
{
    TCAHistogramHandle<TH2D> chADC, chT, chE, sumE, addbackE;
};

// Indexed by CALib module ID (the module's position in the config). Every module in the config gets a set.
std::vector<ModuleHistograms> gHists;

// Clover position on its module, indexed by CALib detector ID; -1 for detectors that are not clovers (CeBr, 0D), which
// are left out of sumE/addbackE. Filled once in main() and only read by the tasks (safe to share between threads).
std::vector<int> gClover;

/* #endregion */

/* #region Tasks ------------------------------------------------------------------------------------------- */

// [kBuild, after BuildChannelHits] Raw ADC, time and calibrated energy of every channel, plus the per-clover crystal
// sum (every crystal hit of a clover, without add-back). Runs before the crosstalk correction, so these spectra are
// uncorrected.
void FillSinglesSpectra(TCAEvent* event)
{
    for (size_t d = 0; d < gClover.size(); d++) // d = detector ID; GetChannelHits(d) are that detector's hits in this event
    {
        for (const auto& hit : event->GetChannelHits(d))
        {
            const auto&  h  = gHists[hit.fChannel->GetModule()->GetModuleID()];
            const double ch = static_cast<double>(hit.fChannel->GetChannelIndex());
            event->Fill(h.chADC, hit.fRaw, ch);
            event->Fill(h.chE, hit.fEnergy, ch);
            event->Fill(h.chT, hit.fTime, ch);
            if (gClover[d] >= 0) event->Fill(h.sumE, hit.fEnergy, static_cast<double>(gClover[d])); // clovers only
        }
    }
}

// [kFill] Add-back energy per clover. CalcAddbackEnergies also turns every hit of a single-channel detector (CeBr, 0D)
// into a detector hit (it is its own "add-back"); those are skipped here, so they never appear in addbackE.
void FillAddBackSpectra(TCAEvent* event)
{
    for (const auto& hit : event->GetDetectorHits())
    {
        const int clover = gClover[hit.fDetector->GetDetectorID()];
        if (clover < 0) continue;
        const auto& h = gHists[hit.fDetector->GetChannel(0)->GetModule()->GetModuleID()]; // a clover's module = its first channel's
        event->Fill(h.addbackE, hit.fEnergy, static_cast<double>(clover));
    }
}

// Opens the sorted output file and labels the y-axis bins of every module's histograms "<index>: <name>", from the
// config. Done on the merged histograms (not before the sort) because ROOT merges labelled axes by label, not by bin.
//   channel* : "<channel>: <detector>", or "<channel>: <detector>E<crystal>" for multi-channel detectors (crystal =
//              1-based position in the config's `channels` list, matching the calibration files, e.g. C3E1)
//   sumE/addbackE: "<position>: <clover>"
// Bins without a detector keep just their number.
void LabelYAxes(const std::string& outputFile, const TCAExperiment& experiment)
{
    std::unique_ptr<TFile> file(TFile::Open(outputFile.c_str(), "UPDATE"));
    if (!file || file->IsZombie()) throw std::runtime_error("[ERROR] Cannot reopen output file " + outputFile + " to label histograms");

    // Labels the y-axis of <dir>/<name> (bin i + 1 gets labels[i], ROOT bins start at 1) and overwrites it in place,
    // so the file keeps a single cycle of each histogram.
    auto label = [&](const char* dir, const char* name, const std::vector<std::string>& labels) {
        TDirectory* d = file->GetDirectory(dir);
        TH2D*       h = d ? d->Get<TH2D>(name) : nullptr;
        if (!h)
        {
            printf("[WARNING] %s/%s not found in %s: not labelled\n", dir, name, outputFile.c_str());
            return;
        }
        for (size_t i = 0; i < labels.size(); i++) h->GetYaxis()->SetBinLabel(static_cast<int>(i) + 1, labels[i].c_str());
        d->cd();
        h->Write("", TObject::kOverwrite);
    };

    for (const auto& module : experiment.GetDAQModules())
    {
        std::vector<std::string> channelLabels, cloverLabels;
        for (const auto& channel : module->GetChannels())
        {
            const size_t       c   = channel->GetChannelIndex();
            const TCADetector* det = channel->GetDetector();
            if (!det)
                channelLabels.push_back(std::to_string(c));
            else if (det->GetNChannels() > 1)
                channelLabels.push_back(Form("%zu: %sE%d", c, det->GetName(), channel->GetDetectorIndex() + 1));
            else
                channelLabels.push_back(Form("%zu: %s", c, det->GetName()));
        }
        for (int i = 0; i < kClovers; i++) cloverLabels.push_back(std::to_string(i));
        for (const auto& det : experiment.GetDetectors())
        {
            const int clover = gClover[det->GetDetectorID()];
            if (clover >= 0 && clover < kClovers && det->GetChannel(0)->GetModule() == module.get()) cloverLabels[clover] = Form("%d: %s", clover, det->GetName());
        }

        for (const char* name : {"channelADC", "channelT", "channelE"}) label(module->GetName(), name, channelLabels);
        for (const char* name : {"sumE", "addbackE"}) label(module->GetName(), name, cloverLabels);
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

    // Clover position on the module = first channel / 4, which is how TylerSort numbers the clovers
    // (channels 0-3 -> 0, 4-7 -> 1, ...).
    gClover.assign(experiment.GetNDetectors(), -1);
    for (const auto& detector : experiment.GetDetectors())
        if (detector->IsType("clover")) gClover[detector->GetDetectorID()] = static_cast<int>(detector->GetChannel(0)->GetChannelIndex() / 4);

    // The crosstalk task is only enabled if a crosstalk matrix was loaded for at least one detector.
    const auto& detectors    = experiment.GetDetectors();
    const bool  hasCrosstalk = std::any_of(detectors.begin(), detectors.end(), [](const auto& det) { return det->HasHitCorrection(); });

    // --- Sorter ---
    TCASorter sorter(&experiment);
    sorter.Configure(args); // threads, -n, and listfile conversion options (--tree-dir, --reconvert, --convert-only)

    // --- Histograms: one set per module ---
    // Declared here, built by Sort(). Add<TH2D>(directory, name, title, nbinsx, xlow, xup, nbinsy, ylow, yup); the
    // title string is "title;x-axis;y-axis;z-axis". y bins are [i, i + 1), so filling with y = i lands in bin i + 1.
    auto&     hm = sorter.GetHistogramManager();
    const int nE = static_cast<int>(kMaxEnergy / kEnergyPerBin);
    const int nT = static_cast<int>(kMaxTime / kTimePerBin);
    for (const auto& module : experiment.GetDAQModules())
    {
        const char* dir   = module->GetName();
        const auto  title = kTitles.count(dir) ? kTitles.at(dir) : std::string(dir);
        const char* t     = title.c_str();
        const int   nCh   = static_cast<int>(module->GetNChannels());

        ModuleHistograms h;
        h.chADC    = hm.Add<TH2D>(dir, "channelADC", Form("%s Raw Energy;ADC (arb.);Channel;Counts/Bin", t), kDAQBins, 0.0, kDAQBins, nCh, 0, nCh);
        h.chT      = hm.Add<TH2D>(dir, "channelT", Form("%s Time;Time (ns);Channel;Counts/%.1f ns", t, kTimePerBin), nT, 0.0, kMaxTime, nCh, 0, nCh);
        h.chE      = hm.Add<TH2D>(dir, "channelE", Form("%s Energy;Energy (keV);Channel;Counts/%.1f keV", t, kEnergyPerBin), nE, 0.0, kMaxEnergy, nCh, 0, nCh);
        h.sumE     = hm.Add<TH2D>(dir, "sumE", Form("%s Energy (Detector Sum);Energy (keV);Detector;Counts/%.1f keV", t, kEnergyPerBin), nE, 0.0, kMaxEnergy, kClovers, 0, kClovers);
        h.addbackE = hm.Add<TH2D>(dir, "addbackE", Form("%s Energy (Detector Addback);Energy (keV);Detector;Counts/%.1f keV", t, kEnergyPerBin), nE, 0.0, kMaxEnergy, kClovers, 0, kClovers);
        gHists.push_back(h); // module IDs are 0, 1, 2, ... in config order, so this index is the module ID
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
    if (!args.convertOnly) LabelYAxes(args.outputFile, experiment); // --convert-only writes no histograms
    return 0;
}
