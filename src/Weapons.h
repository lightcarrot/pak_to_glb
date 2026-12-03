#pragma once
// Which in-game weapon an overridden asset belongs to, from its asset path.
//
// Sea of Thieves names weapon meshes Athena/Content/Models/Props/Weapons/wpn_<weapon>_<set>_<nn>_<x>.uasset, e.g.
// wpn_sniper_rifle_par_01_a (Eye of Reach), wpn_flintlock_pistol_crv_01_a (Flintlock), wpn_dbl_barrel_pistol_... A mod
// replaces one of these files, so the overridden mesh's file name tells which weapon (and which skin set: "par", "crv",
// ...) the model replaces. The kinds and ids are cmh's Custom Models ones (CustomModelsManager::BuildKinds); the
// patterns are the game's mesh names (taken from the game's file list), more specific ones first.
#include <string>

struct FWeaponMatch
{
  std::string Id;        // cmh Custom Models id ("eye_of_reach"), empty when unknown
  std::string Name;      // "Eye of Reach"
  std::string Asset;     // The asset name it was found in ("wpn_sniper_rifle_par_01_a")
  std::string Variant;   // The skin set part of the name ("par_01_a"), when it follows the usual pattern
  bool CmhSupported = false;  // cmh Custom Models has a slot for it
  bool Found() const { return !Name.empty(); }
};

// AssetPath: a pak entry path or an asset name. Empty result when it is not a known weapon
FWeaponMatch MatchWeapon(const std::string& AssetPath);
