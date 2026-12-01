// bg_weapons_layout64.h - x86 -> LP64 field offsets of WeaponDef, WeaponVariantDef and flameTable.
// T5Jool: copied from tools/ffconv/convert.cpp (generated from the headers by tools/ffconv/layout).
// Weapon and flame table text files (mods, iwd) are parsed with retail x86 offsets; these map them.
#pragma once
#include <cstdint>
namespace bgLayout64 {
enum { SZ_WEAPONDEF = 2664, X86SZ_WEAPONDEF = 2056 };
inline constexpr uint32_t kWeaponDefFlat[][3] = {
    {   24,    48,    36},   // playerAnimType .. itemIndex
    {   64,    96,    34},   // iJamFireTime .. fuelTankWeapon
    {  100,   132,    16},   // iTankLifeTime .. stance
    {  388,   696,    12},   // standMountedIndex .. proneMountedIndex
    {  424,   760,   356},   // iReticleCenterSize .. fProneRotMinSpeed
    {  804,  1168,     4},   // hudIconRatio
    {  812,  1184,     4},   // indicatorIconRatio
    {  820,  1200,    24},   // ammoCounterIconRatio .. shotCount
    {  848,  1232,    10},   // iSharedAmmoCapIndex .. ammoCountClipRelative
    {  860,  1244,    26},   // damage .. explosionTag
    {  888,  1272,    28},   // iFireDelay .. spinRate
    {  940,  1352,   211},   // iFireTime .. avoidDropCleanup
    { 1152,  1564,    12},   // stackFire .. stackFireAccuracyDecay
    { 1168,  1584,     9},   // autoAimRange .. mountableWeapon
    { 1180,  1596,     9},   // aimPadding .. crosshairColorChange
    { 1192,  1608,   174},   // moveSpeedScale .. bReloadWhileAds
    { 1368,  1784,    31},   // adsViewErrorMin .. bUseOnlyAltWeaoponHideTagsInAltMode
    { 1404,  1824,    16},   // killIconRatio .. iReloadStartAdd
    { 1428,  1856,    22},   // dualWieldWeaponIndex .. bShowIndicator
    { 1452,  1880,    60},   // isRollingGrenade .. projectileCurvature
    { 1516,  1952,     4},   // projExplosion
    { 1524,  1968,     1},   // projExplosionEffectForceNormalUp
    { 1532,  1984,     1},   // projExplosionEffect2ForceNormalUp
    { 1540,  2000,     1},   // projExplosionEffect3ForceNormalUp
    { 1548,  2016,     1},   // projExplosionEffect4ForceNormalUp
    { 1556,  2032,     1},   // projExplosionEffect5ForceNormalUp
    { 1580,  2080,     2},   // bProjImpactExplode .. bBulletImpactExplode
    { 1584,  2084,    17},   // stickiness .. freezeMovementWhenFiring
    { 1604,  2104,    11},   // lowAmmoWarningThreshold .. isAcousticSensor
    { 1628,  2144,    24},   // vProjectileColor .. projIgnitionDelay
    { 1660,  2184,   152},   // fAdsAimPitch .. maxDist
    { 1836,  2384,    88},   // accuracyGraphKnotCount .. fPlayerPositionDist
    { 1932,  2488,    16},   // iUseHintStringIndex .. vertViewJitter
    { 1952,  2512,    28},   // minDamage .. destabilizeDistance
    { 1996,  2576,    28},   // adsDofStart .. scanPauseTime
    { 2048,  2656,     1},   // doGibbing
    { 2052,  2660,     4},   // maxGibDistance
};
inline constexpr uint32_t kWeaponDefPtrs[][2] = {
    {    0,     0},   // szOverlayName
    {    4,     8},   // gunXModel
    {    8,    16},   // handXModel
    {   12,    24},   // szModeName
    {   16,    32},   // notetrackSoundMapKeys
    {   20,    40},   // notetrackSoundMapValues
    {   60,    88},   // parentWeaponName
    {  116,   152},   // viewFlashEffect
    {  120,   160},   // worldFlashEffect
    {  124,   168},   // pickupSound
    {  128,   176},   // pickupSoundPlayer
    {  132,   184},   // ammoPickupSound
    {  136,   192},   // ammoPickupSoundPlayer
    {  140,   200},   // projectileSound
    {  144,   208},   // pullbackSound
    {  148,   216},   // pullbackSoundPlayer
    {  152,   224},   // fireSound
    {  156,   232},   // fireSoundPlayer
    {  160,   240},   // fireLoopSound
    {  164,   248},   // fireLoopSoundPlayer
    {  168,   256},   // fireLoopEndSound
    {  172,   264},   // fireLoopEndSoundPlayer
    {  176,   272},   // fireStopSound
    {  180,   280},   // fireStopSoundPlayer
    {  184,   288},   // fireLastSound
    {  188,   296},   // fireLastSoundPlayer
    {  192,   304},   // emptyFireSound
    {  196,   312},   // emptyFireSoundPlayer
    {  200,   320},   // crackSound
    {  204,   328},   // whizbySound
    {  208,   336},   // meleeSwipeSound
    {  212,   344},   // meleeSwipeSoundPlayer
    {  216,   352},   // meleeHitSound
    {  220,   360},   // meleeMissSound
    {  224,   368},   // rechamberSound
    {  228,   376},   // rechamberSoundPlayer
    {  232,   384},   // reloadSound
    {  236,   392},   // reloadSoundPlayer
    {  240,   400},   // reloadEmptySound
    {  244,   408},   // reloadEmptySoundPlayer
    {  248,   416},   // reloadStartSound
    {  252,   424},   // reloadStartSoundPlayer
    {  256,   432},   // reloadEndSound
    {  260,   440},   // reloadEndSoundPlayer
    {  264,   448},   // rotateLoopSound
    {  268,   456},   // rotateLoopSoundPlayer
    {  272,   464},   // deploySound
    {  276,   472},   // deploySoundPlayer
    {  280,   480},   // finishDeploySound
    {  284,   488},   // finishDeploySoundPlayer
    {  288,   496},   // breakdownSound
    {  292,   504},   // breakdownSoundPlayer
    {  296,   512},   // finishBreakdownSound
    {  300,   520},   // finishBreakdownSoundPlayer
    {  304,   528},   // detonateSound
    {  308,   536},   // detonateSoundPlayer
    {  312,   544},   // nightVisionWearSound
    {  316,   552},   // nightVisionWearSoundPlayer
    {  320,   560},   // nightVisionRemoveSound
    {  324,   568},   // nightVisionRemoveSoundPlayer
    {  328,   576},   // altSwitchSound
    {  332,   584},   // altSwitchSoundPlayer
    {  336,   592},   // raiseSound
    {  340,   600},   // raiseSoundPlayer
    {  344,   608},   // firstRaiseSound
    {  348,   616},   // firstRaiseSoundPlayer
    {  352,   624},   // putawaySound
    {  356,   632},   // putawaySoundPlayer
    {  360,   640},   // overheatSound
    {  364,   648},   // overheatSoundPlayer
    {  368,   656},   // adsZoomSound
    {  372,   664},   // bounceSound
    {  376,   672},   // standMountedWeapdef
    {  380,   680},   // crouchMountedWeapdef
    {  384,   688},   // proneMountedWeapdef
    {  400,   712},   // viewShellEjectEffect
    {  404,   720},   // worldShellEjectEffect
    {  408,   728},   // viewLastShotEjectEffect
    {  412,   736},   // worldLastShotEjectEffect
    {  416,   744},   // reticleCenter
    {  420,   752},   // reticleSide
    {  780,  1120},   // worldModel
    {  784,  1128},   // worldClipModel
    {  788,  1136},   // rocketModel
    {  792,  1144},   // mountedModel
    {  796,  1152},   // additionalMeleeModel
    {  800,  1160},   // hudIcon
    {  808,  1176},   // indicatorIcon
    {  816,  1192},   // ammoCounterIcon
    {  844,  1224},   // szSharedAmmoCapName
    {  916,  1304},   // spinLoopSound
    {  920,  1312},   // spinLoopSoundPlayer
    {  924,  1320},   // startSpinSound
    {  928,  1328},   // startSpinSoundPlayer
    {  932,  1336},   // stopSpinSound
    {  936,  1344},   // stopSpinSoundPlayer
    { 1164,  1576},   // stackSound
    { 1400,  1816},   // killIcon
    { 1420,  1840},   // szSpawnedGrenadeWeaponName
    { 1424,  1848},   // szDualWieldWeaponName
    { 1512,  1944},   // projectileModel
    { 1520,  1960},   // projExplosionEffect
    { 1528,  1976},   // projExplosionEffect2
    { 1536,  1992},   // projExplosionEffect3
    { 1544,  2008},   // projExplosionEffect4
    { 1552,  2024},   // projExplosionEffect5
    { 1560,  2040},   // projDudEffect
    { 1564,  2048},   // projExplosionSound
    { 1568,  2056},   // projDudSound
    { 1572,  2064},   // mortarShellSound
    { 1576,  2072},   // tankShellSound
    { 1616,  2120},   // parallelBounce
    { 1620,  2128},   // perpendicularBounce
    { 1624,  2136},   // projTrailEffect
    { 1652,  2168},   // projIgnitionEffect
    { 1656,  2176},   // projIgnitionSound
    { 1812,  2336},   // accuracyGraphName[0]
    { 1816,  2344},   // accuracyGraphName[1]
    { 1820,  2352},   // accuracyGraphKnots[0]
    { 1824,  2360},   // accuracyGraphKnots[1]
    { 1828,  2368},   // originalAccuracyGraphKnots[0]
    { 1832,  2376},   // originalAccuracyGraphKnots[1]
    { 1924,  2472},   // szUseHintString
    { 1928,  2480},   // dropHintString
    { 1948,  2504},   // szScript
    { 1980,  2544},   // locationDamageMultipliers
    { 1984,  2552},   // fireRumble
    { 1988,  2560},   // meleeImpactRumble
    { 1992,  2568},   // reloadRumble
    { 2024,  2608},   // flameTableFirstPerson
    { 2028,  2616},   // flameTableThirdPerson
    { 2032,  2624},   // flameTableFirstPersonPtr
    { 2036,  2632},   // flameTableThirdPersonPtr
    { 2040,  2640},   // tagFx_preparationEffect
    { 2044,  2648},   // tagFlash_preparationEffect
};
enum { SZ_WEAPONVARIANTDEF = 288, X86SZ_WEAPONVARIANTDEF = 228 };
inline constexpr uint32_t kWeaponVariantDefFlat[][3] = {
    {    4,     8,     4},   // iVariantCount
    {   28,    56,    36},   // altWeaponIndex .. iAltRaiseTime
    {   68,   104,     4},   // iAmmoIndex
    {   76,   120,    61},   // iClipIndex .. bRapidFire
    {  152,   208,    76},   // dpadIconRatio .. ikLeftHandUiViewerRotation
};
inline constexpr uint32_t kWeaponVariantDefPtrs[][2] = {
    {    0,     0},   // szInternalName
    {    8,    16},   // weapDef
    {   12,    24},   // szDisplayName
    {   16,    32},   // szXAnims
    {   20,    40},   // szAltWeaponName
    {   24,    48},   // hideTags
    {   64,    96},   // szAmmoName
    {   72,   112},   // szClipName
    {  140,   184},   // overlayMaterial
    {  144,   192},   // overlayMaterialLowRes
    {  148,   200},   // dpadIcon
};
enum { SZ_FLAMETABLE = 528, X86SZ_FLAMETABLE = 476 };
inline constexpr uint32_t kFlameTableFlat[][3] = {
    {    0,     0,   424},   // flameVar_streamChunkGravityStart .. flameVar_collisionVolumeScale
};
inline constexpr uint32_t kFlameTablePtrs[][2] = {
    {  424,   424},   // name
    {  428,   432},   // fire
    {  432,   440},   // smoke
    {  436,   448},   // heat
    {  440,   456},   // drips
    {  444,   464},   // streamFuel
    {  448,   472},   // streamFuel2
    {  452,   480},   // streamFlame
    {  456,   488},   // streamFlame2
    {  460,   496},   // flameOffLoopSound
    {  464,   504},   // flameIgniteSound
    {  468,   512},   // flameOnLoopSound
    {  472,   520},   // flameCooldownSound
};
} // namespace bgLayout64
