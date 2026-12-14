// Sun Rays (phase 1: registration and settings only)
//
// Sunlight through windows and glass doors, drawn as patches on floors, objects and Sims. The design is in
// docs/features/sun-rays.md. This first phase registers the feature and its settings and draws nothing: later phases
// read the openings from the story grids (features/wall_openings.h), test the roof with the game's sun shadow map and
// draw the patches in the post-scene chain.
//
// Part of Apex Radiance. Credits: @loinyx

#include "patch_base.h"
#include "apex_version.h"
#include "apex_log.h"

namespace {

constexpr const char* kLogName = "[SunRays]";

struct Params {
    float intensity = 1.0f;
};

Params g_params;

} // namespace

class SunRaysPatch : public ApexPatch {
  public:
    SunRaysPatch() : ApexPatch("SunRays", nullptr) {
        RegisterFloatSetting(&g_params.intensity, "intensity", SettingWidget::Slider, Params{}.intensity, 0.0f, 2.0f,
                             "Sun patch brightness. 1 = the sun's own light; the patch colour is not changed.");
    }

    bool Install() override {
        if (isEnabled) return true;
        lastError.clear();
        isEnabled = true;
        LOG_INFO(std::string(kLogName) + " Installed (phase 1: no rendering yet)");
        return true;
    }

    bool Uninstall() override {
        if (!isEnabled) return true;
        lastError.clear();
        isEnabled = false;
        LOG_INFO(std::string(kLogName) + " Uninstalled");
        return true;
    }

    void Update() override { pendingReinstall = false; }
};

APEX_REGISTER_FEATURE(SunRaysPatch, {.displayName = "Sun Rays",
                                     .description = "Sunlight through windows and glass doors lands on floors, objects and Sims as clear patches. "
                                                    "Part of " APEX_PRODUCT_NAME ". Credits: @loinyx",
                                     .category = "Graphics",
                                     .experimental = true,
                                     .enabledByDefault = false,
                                     .supportedVersions = VERSION_STEAM,
                                     .technicalDetails = {"Phase 1 registers the feature and its settings only; it hooks nothing and draws nothing.",
                                                          "Planned: openings from the story grids, roof test from the game's sun shadow map, patches in the post-scene chain."}});
