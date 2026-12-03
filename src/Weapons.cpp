#include "Weapons.h"

#include "Util.h"

#include <vector>

namespace
{
  struct FKind
  {
    const char* Id;
    const char* Name;
    bool Cmh;
    std::vector<const char*> Patterns;  // Lower-case parts of the asset name. The first kind with a match wins
  };

  const std::vector<FKind>& Kinds()
  {
    static const std::vector<FKind> K = {
      // cmh Custom Models kinds (ids as in CustomModelsManager::BuildKinds)
      { "double_barrel", "Double Barrel Pistol", true,
        { "dbl_barrel_pistol", "double_barrel_pistol", "ovr_barrel_pistol", "dbl_barrel", "double_barrel", "doublebarrel" } },
      { "blunderbuss", "Blunderbuss", true, { "blunderbuss" } },
      { "eye_of_reach", "Eye of Reach", true, { "sniper_rifle", "eyeofreach", "eye_of_reach" } },
      { "flintlock", "Flintlock Pistol", true, { "flintlock_pistol", "flintlock", "wpn_pistol" } },
      { "heavy_sword", "Heavy Sword", true, { "heavy_sword", "heavysword", "greatsword" } },
      { "throwing_knives", "Throwing Knives", true, { "throwing_knife", "throwingknife", "throwing_knives" } },
      { "cutlass", "Cutlass", true, { "cutlass", "wpn_sword_" } },
      // Other weapons: named, but cmh has no Custom Models slot for them
      { "", "Rapier", false, { "wpn_rapier" } },
      { "", "Harpoon Gun", false, { "wpn_harpoon_gun" } },
      { "", "Harpoon", false, { "wpn_harpoon" } },
      { "", "Blowpipe", false, { "wpn_blowpipe" } },
      { "", "Musket", false, { "wpn_musket" } },
      { "", "Boarding Axe", false, { "wpn_boarding" } },
      { "", "Trident", false, { "wpn_trident" } },
      { "", "Coral Dagger", false, { "wpn_coral_dagger" } },
      { "", "Knife", false, { "wpn_knife" } },
    };
    return K;
  }

  // "wpn_sniper_rifle_par_01_a" with the weapon part "sniper_rifle" -> "par_01_a"
  std::string VariantOf(const std::string& Asset, const std::string& Pattern)
  {
    const size_t At = Asset.find(Pattern);
    if (At == std::string::npos)
      return std::string();
    size_t From = At + Pattern.size();
    while (From < Asset.size() && Asset[From] == '_')
      ++From;
    return Asset.substr(From);
  }
}

FWeaponMatch MatchWeapon(const std::string& AssetPath)
{
  FWeaponMatch M;
  std::string Name = util::Lower(AssetPath);
  const size_t Slash = Name.find_last_of("/\\");
  if (Slash != std::string::npos)
    Name = Name.substr(Slash + 1);
  const size_t Dot = Name.find('.');
  if (Dot != std::string::npos)
    Name = Name.substr(0, Dot);
  for (const FKind& K : Kinds())
    for (const char* P : K.Patterns)
      if (Name.find(P) != std::string::npos) {
        M.Id = K.Id;
        M.Name = K.Name;
        M.CmhSupported = K.Cmh;
        M.Asset = Name;
        M.Variant = VariantOf(Name, P);
        return M;
      }
  return M;
}
