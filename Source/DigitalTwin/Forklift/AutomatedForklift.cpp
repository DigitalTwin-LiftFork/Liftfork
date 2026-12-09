#include "Forklift/AutomatedForklift.h"
#include "Forklift/ForkliftTransportComponent.h"
#include "Forklift/ForkliftPlayerController.h"
#include "Forklift/FactoryTrafficTestCart.h"
#include "Forklift/FactoryPedestrian.h"
#include "Forklift/ForkliftSafetyZone.h"
#include "Forklift/Pallet.h"
#include "Forklift/WoodPallet.h"
#include "Forklift/ForkliftNavigationSensorComponent.h"
#include "Forklift/ForkliftSlamComponent.h"
#include "Components/BoxComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Components/SceneComponent.h"
#include "Camera/CameraComponent.h"
#include "Components/SceneCaptureComponent2D.h"
#include "GameFramework/SpringArmComponent.h"
#include "Engine/TextureRenderTarget2D.h"
#include "PhysicsEngine/PhysicsConstraintComponent.h"
#include "PhysicalMaterials/PhysicalMaterial.h"
#include "DrawDebugHelpers.h"
#include "Engine/EngineTypes.h"
#include "Engine/Engine.h"
#include "EngineUtils.h"
#include "Engine/OverlapResult.h"
#include "UnrealClient.h"
#include "Engine/World.h"
#include "Engine/Light.h"
#include "Engine/RectLight.h"
#include "Engine/PostProcessVolume.h"
#include "Components/LightComponent.h"
#include "InputCoreTypes.h"
#include "UObject/ConstructorHelpers.h"
#include "Misc/FileHelper.h"
#include "Misc/Paths.h"
#include "HAL/FileManager.h"

namespace Forklift
{
	static UStaticMesh* Body() { static ConstructorHelpers::FObjectFinder<UStaticMesh> M(TEXT("/Game/DigitalTwin/Art/R16HD/Imported/Body_Actual.Body_Actual")); return M.Object; }
	static UStaticMesh* Underframe() { static ConstructorHelpers::FObjectFinder<UStaticMesh> M(TEXT("/Game/DigitalTwin/Art/R16HD/Imported/Underframe_Actual.Underframe_Actual")); return M.Object; }
	static UStaticMesh* DriveWheel() { static ConstructorHelpers::FObjectFinder<UStaticMesh> M(TEXT("/Game/DigitalTwin/Art/R16HD/Imported/DriveSteerWheel_Actual.DriveSteerWheel_Actual")); return M.Object; }
	static UStaticMesh* LoadWheel() { static ConstructorHelpers::FObjectFinder<UStaticMesh> M(TEXT("/Game/DigitalTwin/Art/R16HD/Imported/LoadWheel_Actual.LoadWheel_Actual")); return M.Object; }
	static UStaticMesh* MastOuter() { static ConstructorHelpers::FObjectFinder<UStaticMesh> M(TEXT("/Game/DigitalTwin/Art/R16HD/Imported/MastOuter_Actual.MastOuter_Actual")); return M.Object; }
	static UStaticMesh* MastInner() { static ConstructorHelpers::FObjectFinder<UStaticMesh> M(TEXT("/Game/DigitalTwin/Art/R16HD/Imported/MastInner_Actual.MastInner_Actual")); return M.Object; }
	static UStaticMesh* MastLift() { static ConstructorHelpers::FObjectFinder<UStaticMesh> M(TEXT("/Game/DigitalTwin/Art/R16HD/Imported/MastLift_Actual.MastLift_Actual")); return M.Object; }
	static UStaticMesh* Reach() { static ConstructorHelpers::FObjectFinder<UStaticMesh> M(TEXT("/Game/DigitalTwin/Art/R16HD/Imported/ReachCarriage_Actual.ReachCarriage_Actual")); return M.Object; }
	static UStaticMesh* Carriage() { static ConstructorHelpers::FObjectFinder<UStaticMesh> M(TEXT("/Game/DigitalTwin/Art/R16HD/Imported/ForkCarriage_Actual.ForkCarriage_Actual")); return M.Object; }
	static UStaticMesh* LeftFork() { static ConstructorHelpers::FObjectFinder<UStaticMesh> M(TEXT("/Game/DigitalTwin/Art/R16HD/Imported/ForkLeft_Actual.ForkLeft_Actual")); return M.Object; }
	static UStaticMesh* RightFork() { static ConstructorHelpers::FObjectFinder<UStaticMesh> M(TEXT("/Game/DigitalTwin/Art/R16HD/Imported/ForkRight_Actual.ForkRight_Actual")); return M.Object; }
	static UStaticMesh* SensorHousing() { static ConstructorHelpers::FObjectFinder<UStaticMesh> M(TEXT("/Engine/BasicShapes/Cylinder.Cylinder")); return M.Object; }
}

UStaticMeshComponent* AAutomatedForklift::CreateVisual(const TCHAR* Name, USceneComponent* Parent)
{
	UStaticMeshComponent* Result = CreateDefaultSubobject<UStaticMeshComponent>(Name);
	Result->SetupAttachment(Parent);
	Result->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Result->SetGenerateOverlapEvents(false);
	return Result;
}

AAutomatedForklift::AAutomatedForklift()
{
	PrimaryActorTick.bCanEverTick = true;
	TransportCoordinator = CreateDefaultSubobject<UForkliftTransportComponent>(TEXT("TransportCoordinator"));
	BodyCollision = CreateDefaultSubobject<UBoxComponent>(TEXT("BodyCollision"));
	SetRootComponent(BodyCollision);
	BodyCollision->SetCollisionProfileName(TEXT("Pawn"));

	BodyCollision->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Ignore);
	NavigationSensor = CreateDefaultSubobject<UForkliftNavigationSensorComponent>(TEXT("RearBodyLidarImu"));
	NavigationSensor->SetupAttachment(BodyCollision);

	// PhysicsActor pallets use ECC_PhysicsBody. The broad chassis proxy ends
	// 10 cm behind the tine roots (the tine roots start at x=+20 cm from the
	// mast), so blocking pallets here stops chassis penetration while leaving
	// the two fork insertion corridors open.
	BodyCollision->SetCollisionResponseToChannel(ECC_PhysicsBody, ECR_Block);
	// One rear-body LiDAR/IMU and one SLAM consumer.  The components are kept
	// independent of the moving fork RGB-D camera.
	SlamComponent = CreateDefaultSubobject<UForkliftSlamComponent>(TEXT("LidarSlam"));

// LiDAR support pole
// 50 cm enters the chassis, with the remaining pole above the body.
constexpr float LidarPoleHeightCm = 750.f;
const float SensorColumnX = Dimensions.OverallLengthCm * .5f - 10.f;
const float PoleBottomZ = Dimensions.BodyHeightCm * .5f - 50.f;
const float SensorZ = PoleBottomZ + LidarPoleHeightCm;

LidarPole7mRebuilt = CreateVisual(TEXT("LidarPole7mRebuilt"), BodyCollision);
LidarPole7mRebuilt->SetStaticMesh(Forklift::SensorHousing());
LidarPole7mRebuilt->SetRelativeLocation(
    FVector(SensorColumnX, 0.f, PoleBottomZ + LidarPoleHeightCm * .5f)
);
LidarPole7mRebuilt->SetRelativeScale3D(
    FVector(.08f, .08f, LidarPoleHeightCm / 100.f)
);

NavigationSensor->SetRelativeLocation(
    FVector(SensorColumnX, 0.f, SensorZ)
);
	NavigationSensor->SetRelativeRotation(FRotator::ZeroRotator);
	NavigationSensorVisual = CreateVisual(TEXT("RearBodyLidarImuHousing"), NavigationSensor);
	NavigationSensorVisual->SetStaticMesh(Forklift::SensorHousing());
	NavigationSensorVisual->SetRelativeScale3D(FVector(.14f, .14f, .08f));
	NavigationSensorVisual->SetRelativeLocation(FVector::ZeroVector);
	LidarBodyOccluder = CreateDefaultSubobject<UBoxComponent>(TEXT("LidarBodyOccluder"));
	LidarBodyOccluder->SetupAttachment(BodyCollision);
	LidarMastOccluder = CreateDefaultSubobject<UBoxComponent>(TEXT("LidarMastOccluder"));
	CameraBoom = CreateDefaultSubobject<USpringArmComponent>(TEXT("ForkliftRearThreeQuarterCameraBoom"));
	CameraBoom->SetupAttachment(BodyCollision);
	CameraBoom->TargetArmLength = 700.f;
	CameraBoom->SetRelativeLocation(FVector(0.f, 0.f, 120.f));
	CameraBoom->SetRelativeRotation(FRotator(-24.f, -35.f, 0.f));
	CameraBoom->bUsePawnControlRotation = false;
	CameraBoom->bInheritPitch = false;
	CameraBoom->bInheritYaw = true;
	CameraBoom->bInheritRoll = false;
	CameraBoom->bDoCollisionTest = true;
	FollowCamera = CreateDefaultSubobject<UCameraComponent>(TEXT("ForkliftRearThreeQuarterCamera"));
	FollowCamera->SetupAttachment(CameraBoom, USpringArmComponent::SocketName);
	FollowCamera->bUsePawnControlRotation = false;
	BodyVisual = CreateVisual(TEXT("BodyVisual_ReplaceMesh"), BodyCollision);
	UnderframeVisual = CreateVisual(TEXT("UnderframeVisual_ReplaceMesh"), BodyCollision);
	DriveWheelVisual = CreateVisual(TEXT("DriveWheelVisual_ReplaceMesh"), BodyCollision);
	LeftLoadWheelVisual = CreateVisual(TEXT("LeftLoadWheelVisual_ReplaceMesh"), BodyCollision);
	RightLoadWheelVisual = CreateVisual(TEXT("RightLoadWheelVisual_ReplaceMesh"), BodyCollision);
	LiftPhysicsBody = CreateDefaultSubobject<UBoxComponent>(TEXT("LiftPhysicsBody")); LiftPhysicsBody->SetupAttachment(BodyCollision);
	ReachPhysicsBody = CreateDefaultSubobject<UBoxComponent>(TEXT("ReachPhysicsBody")); ReachPhysicsBody->SetupAttachment(LiftPhysicsBody);
	ForkPhysicsBody = CreateDefaultSubobject<UBoxComponent>(TEXT("ForkPhysicsBody")); ForkPhysicsBody->SetupAttachment(ReachPhysicsBody);
	LiftConstraint = CreateDefaultSubobject<UPhysicsConstraintComponent>(TEXT("LiftConstraint_Z")); LiftConstraint->SetupAttachment(BodyCollision);
	ReachConstraint = CreateDefaultSubobject<UPhysicsConstraintComponent>(TEXT("ReachConstraint_X")); ReachConstraint->SetupAttachment(LiftPhysicsBody);
	SideShiftConstraint = CreateDefaultSubobject<UPhysicsConstraintComponent>(TEXT("SideShiftConstraint_Y")); SideShiftConstraint->SetupAttachment(ReachPhysicsBody);
	LeftForkFixedConstraint = CreateDefaultSubobject<UPhysicsConstraintComponent>(TEXT("LeftForkFixedConstraint")); LeftForkFixedConstraint->SetupAttachment(ForkPhysicsBody);
	RightForkFixedConstraint = CreateDefaultSubobject<UPhysicsConstraintComponent>(TEXT("RightForkFixedConstraint")); RightForkFixedConstraint->SetupAttachment(ForkPhysicsBody);
	MastAssembly = CreateDefaultSubobject<USceneComponent>(TEXT("MastAssembly")); MastAssembly->SetupAttachment(BodyCollision);
	LidarMastOccluder->SetupAttachment(MastAssembly);
	LeftMastRailCollision = CreateDefaultSubobject<UBoxComponent>(TEXT("LeftMastRailCollision"));
	RightMastRailCollision = CreateDefaultSubobject<UBoxComponent>(TEXT("RightMastRailCollision"));
	MastTopCrossbarCollision = CreateDefaultSubobject<UBoxComponent>(TEXT("MastTopCrossbarCollision"));
	for (UBoxComponent* MastPart : {LeftMastRailCollision.Get(), RightMastRailCollision.Get(), MastTopCrossbarCollision.Get()})
	{
		MastPart->SetupAttachment(MastAssembly);
		MastPart->SetCollisionProfileName(TEXT("BlockAll"));
		MastPart->SetCollisionObjectType(ECC_WorldDynamic);
		MastPart->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		MastPart->SetSimulatePhysics(false);
		MastPart->SetEnableGravity(false);
	}

	MastOuterVisual = CreateVisual(TEXT("MastOuterVisual_ReplaceMesh"), MastAssembly);
	MastInnerVisual = CreateVisual(TEXT("MastInnerVisual_ReplaceMesh"), MastAssembly);
	MastLiftVisual = CreateVisual(TEXT("MastLiftVisual_ReplaceMesh"), MastAssembly);
	LiftCarriage = CreateDefaultSubobject<USceneComponent>(TEXT("LiftCarriage")); LiftCarriage->SetupAttachment(LiftPhysicsBody);
	ReachCarriage = CreateDefaultSubobject<USceneComponent>(TEXT("ReachCarriage")); ReachCarriage->SetupAttachment(ReachPhysicsBody);
	ReachVisual = CreateVisual(TEXT("ReachVisual_ReplaceMesh"), ReachCarriage);
	ForkCarriage = CreateDefaultSubobject<USceneComponent>(TEXT("ForkCarriage")); ForkCarriage->SetupAttachment(ForkPhysicsBody);
	PalletSensorCapture = CreateDefaultSubobject<USceneCaptureComponent2D>(TEXT("PalletInsertionSensorCapture"));
	PalletSensorCapture->SetupAttachment(ForkCarriage);
	PalletSensorCapture->bCaptureEveryFrame = false;
	PalletSensorCapture->bCaptureOnMovement = false;
	// The RGB detector consumes FColor pixels.  Capture final LDR scene colour
	// into the RGBA8 target explicitly; relying on the component default can
	// select HDR scene colour and clamp most of the image white on readback.
	PalletSensorCapture->CaptureSource = ESceneCaptureSource::SCS_FinalColorLDR;
	PalletSensorCapture->PostProcessSettings.bOverride_AutoExposureMethod = true;
	PalletSensorCapture->PostProcessSettings.AutoExposureMethod = EAutoExposureMethod::AEM_Manual;
	PalletSensorCapture->PostProcessSettings.bOverride_AutoExposureBias = true;
	PalletSensorCapture->PostProcessSettings.AutoExposureBias = PalletSensorExposureBias;
	// Scene-capture post process settings have no effect when their blend weight
	// is zero.  The merged actor did not explicitly protect this sensor from the
	// level volume's EV/physical-camera settings; keep the exposure self-contained
	// and record it per capture so PIE evidence can establish the actual cause.
	PalletSensorCapture->PostProcessBlendWeight = 1.f;
	PalletSensorCapture->PostProcessSettings.bOverride_AutoExposureApplyPhysicalCameraExposure = true;
	PalletSensorCapture->PostProcessSettings.AutoExposureApplyPhysicalCameraExposure = false;
	// Manual is still a fixed exposure method.  EyeAdaptation must remain enabled
	// for UE to apply AutoExposureBias; disabling the show flag makes the renderer
	// force the compensation to 1.0, so every EV sweep frame becomes identical.
	PalletSensorCapture->ShowFlags.SetEyeAdaptation(true);
	PalletSensorCapture->ShowFlags.SetTonemapper(true);
	PalletSensorCapture->ShowFlags.SetPostProcessing(true);
	// The sensor target is source imagery only. HUD content is drawn after
	// capture, and editor-style debug primitives are excluded here.
	PalletSensorCapture->ShowFlags.SetOnScreenDebug(false);
	PalletSensorCapture->ShowFlags.SetCompositeDebugPrimitives(false);

	PalletSensorRenderTarget = CreateDefaultSubobject<UTextureRenderTarget2D>(TEXT("PalletInsertionSensorRenderTarget"));
	PalletSensorRenderTarget->RenderTargetFormat = RTF_RGBA8;
	PalletSensorRenderTarget->ClearColor = FLinearColor::Black;
	PalletSensorRenderTarget->bForceLinearGamma = false;
	// FinalColorLDR must use a real 8-bit sRGB-like target.  InitAutoFormat can
	// select an HDR resource from inherited defaults, then DrawTexture/ReadPixels
	// each apply a different conversion and the preview looks clipped white.
	PalletSensorRenderTarget->InitCustomFormat(960, 540, PF_B8G8R8A8, false);
	PalletSensorRenderTarget->TargetGamma = 2.2f;
	PalletSensorCapture->TextureTarget = PalletSensorRenderTarget;
	PalletSensorDepthCapture = CreateDefaultSubobject<USceneCaptureComponent2D>(TEXT("PalletInsertionSensorDepthCapture"));
	PalletSensorDepthCapture->SetupAttachment(ForkCarriage);
	PalletSensorDepthCapture->bCaptureEveryFrame = false;
	PalletSensorDepthCapture->bCaptureOnMovement = false;
	PalletSensorDepthCapture->CaptureSource = ESceneCaptureSource::SCS_SceneDepth;
	PalletSensorDepthCapture->ShowFlags.SetOnScreenDebug(false);
	PalletSensorDepthCapture->ShowFlags.SetCompositeDebugPrimitives(false);
	PalletSensorDepthRenderTarget = CreateDefaultSubobject<UTextureRenderTarget2D>(TEXT("PalletInsertionSensorDepthRenderTarget"));
	// SceneDepth is stored in float R.  PF_FloatRGBA is used rather than a
	// single-channel target because UE's CPU ReadFloat16Pixels path supports it
	// consistently across D3D render-target readback implementations.
	PalletSensorDepthRenderTarget->RenderTargetFormat = RTF_RGBA16f;
	PalletSensorDepthRenderTarget->ClearColor = FLinearColor::Black;
	PalletSensorDepthRenderTarget->InitCustomFormat(960, 540, PF_FloatRGBA, false);
	PalletSensorDepthCapture->TextureTarget = PalletSensorDepthRenderTarget;
#if WITH_EDITORONLY_DATA
	if (PalletSensorRenderTarget) PalletSensorRenderTarget->AssetImportData = nullptr;
	if (PalletSensorDepthRenderTarget) PalletSensorDepthRenderTarget->AssetImportData = nullptr;
#endif

	ForkBackrestCollision = CreateDefaultSubobject<UBoxComponent>(TEXT("ForkBackrestCollision"));
	ForkBackrestCollision->SetupAttachment(ForkCarriage);
	ForkBackrestCollision->SetBoxExtent(FVector(5.f, 40.f, 35.f));
	ForkBackrestCollision->SetRelativeLocation(FVector(15.f, 0.f, 35.f));
	ForkBackrestCollision->SetCollisionProfileName(TEXT("BlockAllDynamic"));
	ForkBackrestCollision->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
	ForkBackrestCollision->SetSimulatePhysics(false);
	ForkCarriageVisual = CreateVisual(TEXT("ForkCarriageVisual_ReplaceMesh"), ForkCarriage);
	LeftForkVisual = CreateVisual(TEXT("LeftForkVisual_ReplaceMesh"), ForkCarriage);
	RightForkVisual = CreateVisual(TEXT("RightForkVisual_ReplaceMesh"), ForkCarriage);
	ForkCollision = CreateDefaultSubobject<UBoxComponent>(TEXT("ForkCollision")); ForkCollision->SetupAttachment(ForkCarriage);
	// This is only the broad pickup-query volume; tine collision stays separated
	// so the forks can pass through the pallet's two lower openings.
	ForkCollision->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	LeftForkCollision = CreateDefaultSubobject<UBoxComponent>(TEXT("LeftForkCollision")); LeftForkCollision->SetupAttachment(ForkCarriage);
	RightForkCollision = CreateDefaultSubobject<UBoxComponent>(TEXT("RightForkCollision")); RightForkCollision->SetupAttachment(ForkCarriage);
	for (UBoxComponent* Tine : {LeftForkCollision.Get(), RightForkCollision.Get()})
	{
		Tine->SetCollisionProfileName(TEXT("BlockAll"));
		Tine->SetCollisionObjectType(ECC_WorldDynamic);
	}

	// Match the two fixed red support legs in Underframe_Actual.  The root body
	// intentionally ignores physics bodies so forks can enter a pallet; these
	// narrow shapes provide the missing lower-frame obstruction test instead.

	// Match the two fixed red support legs in Underframe_Actual.

	LeftSupportLegCollision = CreateDefaultSubobject<UBoxComponent>(TEXT("LeftSupportLegCollision"));
	RightSupportLegCollision = CreateDefaultSubobject<UBoxComponent>(TEXT("RightSupportLegCollision"));
	for (UBoxComponent* SupportLeg : {LeftSupportLegCollision.Get(), RightSupportLegCollision.Get()})
	{
		SupportLeg->SetupAttachment(BodyCollision);
		SupportLeg->SetCollisionProfileName(TEXT("BlockAll"));
		SupportLeg->SetCollisionObjectType(ECC_WorldDynamic);
	}
	for (UBoxComponent* Occluder : {LidarBodyOccluder.Get(), LidarMastOccluder.Get()})
	{
		Occluder->SetCollisionEnabled(ECollisionEnabled::QueryOnly);
		Occluder->SetCollisionResponseToAllChannels(ECR_Ignore);
		Occluder->SetCollisionResponseToChannel(ECC_Visibility, ECR_Block);
		Occluder->SetGenerateOverlapEvents(false);
	}

	BodyVisual->SetStaticMesh(Forklift::Body()); UnderframeVisual->SetStaticMesh(Forklift::Underframe());
	DriveWheelVisual->SetStaticMesh(Forklift::DriveWheel()); LeftLoadWheelVisual->SetStaticMesh(Forklift::LoadWheel()); RightLoadWheelVisual->SetStaticMesh(Forklift::LoadWheel());
	MastOuterVisual->SetStaticMesh(Forklift::MastOuter()); MastInnerVisual->SetStaticMesh(Forklift::MastInner()); MastLiftVisual->SetStaticMesh(Forklift::MastLift());
	ReachVisual->SetStaticMesh(Forklift::Reach()); ForkCarriageVisual->SetStaticMesh(Forklift::Carriage());
	LeftForkVisual->SetStaticMesh(Forklift::LeftFork()); RightForkVisual->SetStaticMesh(Forklift::RightFork());
	AutoPossessAI = EAutoPossessAI::Disabled;
	bUseControllerRotationPitch = false;
	bUseControllerRotationYaw = false;
	bUseControllerRotationRoll = false;
}

void AAutomatedForklift::OnConstruction(const FTransform& Transform) {
    Super::OnConstruction(Transform); ApplyDimensions();
#if WITH_EDITORONLY_DATA
	if (PalletSensorRenderTarget) PalletSensorRenderTarget->AssetImportData = nullptr;
	if (PalletSensorDepthRenderTarget) PalletSensorDepthRenderTarget->AssetImportData = nullptr;
#endif
}
void AAutomatedForklift::PostLoad()
{
	Super::PostLoad();
#if WITH_EDITORONLY_DATA
	// Generated camera targets have no imported source file. Inherited CDO import
	// metadata is a private editor object and cannot be serialized into a level.
	if (PalletSensorRenderTarget) PalletSensorRenderTarget->AssetImportData = nullptr;
	if (PalletSensorDepthRenderTarget) PalletSensorDepthRenderTarget->AssetImportData = nullptr;
#endif
}
void AAutomatedForklift::BeginPlay()
{
	Super::BeginPlay();

	bAutoApproachStraightDiagnostic = false; // diagnostics never persist into normal auto pickup
	// Existing Factory actors may have serialized the old zero-EV camera value.
	// Lift that legacy default so the RGB preview remains visible in the aisle.
	if (bPalletSensorUseManualExposure && FMath::IsNearlyZero(PalletSensorExposureBias))
		PalletSensorExposureBias = 1.f;

	// Keep the paired constructor-owned render targets.  develop2 recreated only
	// the RGB target here, leaving depth on its original target; that split their
	// lifetime/configuration after the merge and made RGB capture depend on an
	// implicit SceneCapture default.  Both streams now retain their explicit
	// format/source configuration and are rebound together below.
	UpdatePalletSensorSettings();
	ApplyFactoryRectLightCalibration();
	// The root collision is centred on the actor. Map1 actors authored at floor Z=0 must be lifted to their collision centre.
	const float MinimumCenterHeight = Dimensions.BodyHeightCm * .5f + 2.f;
	if (GetActorLocation().Z < MinimumCenterHeight)
	{
		const FVector CorrectedLocation(GetActorLocation().X, GetActorLocation().Y, MinimumCenterHeight);
		if (bEnableDriveDebug) UE_LOG(LogTemp, Warning, TEXT("Forklift corrected floor placement from %s to %s"), *GetActorLocation().ToString(), *CorrectedLocation.ToString());
		SetActorLocation(CorrectedLocation, false, nullptr, ETeleportType::TeleportPhysics);
	}
	// Constraints must see the final chassis pose. Configuring them before this
	// placement correction created an implicit first-frame displacement.
	ConfigureKinematicForkMechanism();
	// Existing Factory actors can retain the former default as a serialized value.
	if (FMath::IsNearlyEqual(ForkLoadFrictionCoefficient, .25f)) ForkLoadFrictionCoefficient = .65f;
	ForkContactPhysicalMaterial = NewObject<UPhysicalMaterial>(this, TEXT("ForkLoadContactMaterial"));
	ForkContactPhysicalMaterial->Friction = FMath::Max(0.f, ForkLoadFrictionCoefficient);
	ForkContactPhysicalMaterial->Restitution = .02f;
	ForkContactPhysicalMaterial->bOverrideFrictionCombineMode = true;
	ForkContactPhysicalMaterial->FrictionCombineMode = EFrictionCombineMode::Multiply;
	if (LeftForkCollision) LeftForkCollision->SetPhysMaterialOverride(ForkContactPhysicalMaterial);
	if (RightForkCollision) RightForkCollision->SetPhysMaterialOverride(ForkContactPhysicalMaterial);
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_COLLISION_FIX_V2] BeginPlay forklift=%s class=%s path=%s controller=%s locallyControlled=%d version=2026-10-12-v4"),
		*GetName(), *GetClass()->GetName(), *GetPathName(), *GetNameSafe(GetController()), IsLocallyControlled());
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_SENSOR] carriage-mounted sensor parent=%s relative=%s rotation=%s fov=%.1f (drawing offsets H=%.1f L=%.1f B=%.1f cm)"),
		*GetNameSafe(PalletSensorCapture ? PalletSensorCapture->GetAttachParent() : nullptr),
		PalletSensorCapture ? *PalletSensorCapture->GetRelativeLocation().ToString() : TEXT("(missing)"),
		PalletSensorCapture ? *PalletSensorCapture->GetRelativeRotation().ToString() : TEXT("(missing)"), PalletSensorFieldOfViewDeg,
		PalletSensorHeightAboveForkTopCm, PalletSensorLateralOffsetFromCenterCm, PalletSensorForwardOfBackrestCm);
	LogSceneLightingAudit();
}

void AAutomatedForklift::ApplyDimensions()
{
	// These are component-local model pivots, in centimetres.  They match the
	// R16HD FBX source assembly: the kinematic nodes remain at their original
	// travel origins, while the mesh pivots place the reach and fork hardware.
	constexpr float ReachVisualBaseHeightCm = 35.f;
	constexpr float ForkMountForwardOffsetCm = 20.f;
	constexpr float ForkCarriageBaseHeightCm = 10.f;
	// Remove stale support parts from previously saved Blueprints.
	TArray<UStaticMeshComponent*> ExistingSensorMeshes;
	GetComponents<UStaticMeshComponent>(ExistingSensorMeshes);
	for (UStaticMeshComponent* Mesh : ExistingSensorMeshes)
	{
		if (Mesh && (Mesh->GetName().StartsWith(TEXT("LidarPole6m")) ||
			Mesh->GetName().StartsWith(TEXT("NavigationSensorSupportColumn")) ||
			Mesh->GetName().StartsWith(TEXT("NavigationSensorSupportBase")) ||
			Mesh->GetName().StartsWith(TEXT("LidarPoleFoot6m"))))
		{
			Mesh->DestroyComponent();
		}
	}
	if (!IsValid(LidarPole7mRebuilt))
	{
		LidarPole7mRebuilt = NewObject<UStaticMeshComponent>(this, TEXT("LidarPole7mRebuilt_Runtime"));
		if (LidarPole7mRebuilt)
		{
			LidarPole7mRebuilt->SetupAttachment(BodyCollision);
			LidarPole7mRebuilt->SetStaticMesh(Forklift::SensorHousing());
			LidarPole7mRebuilt->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			LidarPole7mRebuilt->RegisterComponent();
		}
	}
	BodyCollision->SetBoxExtent(FVector(Dimensions.OverallLengthCm * .5f, Dimensions.MaximumWidthCm * .5f, Dimensions.BodyHeightCm * .5f));
	// 50 cm enters the chassis so the pole joins cleanly; 700 cm remains
	// visible above the body roof.
	constexpr float LidarPoleHeightCm = 750.f;
	const float PoleBottomZ = Dimensions.BodyHeightCm * .5f - 50.f;
	const float SensorColumnX = Dimensions.OverallLengthCm * .5f - 10.f;
	const float SensorZ = PoleBottomZ + LidarPoleHeightCm;
	NavigationSensor->SetRelativeLocation(FVector(SensorColumnX, 0.f, SensorZ));
	if (IsValid(LidarPole7mRebuilt))
	{
		LidarPole7mRebuilt->AttachToComponent(BodyCollision, FAttachmentTransformRules::KeepRelativeTransform);
		LidarPole7mRebuilt->SetStaticMesh(Forklift::SensorHousing());
		LidarPole7mRebuilt->SetRelativeLocation(FVector(SensorColumnX, 0.f, PoleBottomZ + LidarPoleHeightCm * .5f));
		LidarPole7mRebuilt->SetRelativeScale3D(FVector(.08f, .08f, LidarPoleHeightCm / 100.f));
	}
	// Query-only representations preserve self-occlusion for line traces without
	// changing the chassis/mast's existing physics collision responses.
	LidarBodyOccluder->SetRelativeLocation(FVector::ZeroVector);
	LidarBodyOccluder->SetBoxExtent(BodyCollision->GetUnscaledBoxExtent());
	LidarMastOccluder->SetRelativeLocation(FVector(0.f, 0.f, Dimensions.MaximumLiftHeightCm * .5f));
	LidarMastOccluder->SetBoxExtent(FVector(12.f, Dimensions.MastWidthCm * .5f, Dimensions.MaximumLiftHeightCm * .5f));
	// The imported mast visuals have collision disabled so they never interfere
	// with the fork camera.  Keep their physical representation narrow and on
	// the actual two uprights; do not close the central fork/carriage passage.
	const float MastRailHalfThicknessCm = 6.f;
	const float MastRailHalfWidthCm = 6.f;
	const float MastRailYcm = FMath::Max(0.f, Dimensions.MastWidthCm * .5f - MastRailHalfWidthCm);
	const float MastRailHalfHeightCm = Dimensions.MaximumLiftHeightCm * .5f;
	LeftMastRailCollision->SetRelativeLocation(FVector(0.f, -MastRailYcm, MastRailHalfHeightCm));
	RightMastRailCollision->SetRelativeLocation(FVector(0.f, MastRailYcm, MastRailHalfHeightCm));
	LeftMastRailCollision->SetBoxExtent(FVector(MastRailHalfThicknessCm, MastRailHalfWidthCm, MastRailHalfHeightCm));
	RightMastRailCollision->SetBoxExtent(FVector(MastRailHalfThicknessCm, MastRailHalfWidthCm, MastRailHalfHeightCm));
	MastTopCrossbarCollision->SetRelativeLocation(FVector(0.f, 0.f, Dimensions.MaximumLiftHeightCm - MastRailHalfWidthCm));
	MastTopCrossbarCollision->SetBoxExtent(FVector(MastRailHalfThicknessCm, Dimensions.MastWidthCm * .5f, MastRailHalfWidthCm));
	// The original lowest fork datum is MastAssembly, not the body origin or
	// a physics-body centre. Preserve it exactly for LiftCm=0.
	LiftPhysicsBody->SetRelativeLocation(FVector(Dimensions.OverallLengthCm * .5f - 10.f, 0.f, -Dimensions.BodyHeightCm * .5f)); LiftPhysicsBody->SetBoxExtent(FVector(35.f, Dimensions.MastWidthCm * .5f, 80.f));
	ReachPhysicsBody->SetRelativeLocation(FVector::ZeroVector); ReachPhysicsBody->SetBoxExtent(FVector(35.f, Dimensions.MastWidthCm * .5f, 35.f));
	// The fork carrier's own shape is only a tiny non-contact physics host.
	// The welded left/right tine boxes below are the real, separated contact
	// geometry; do not fill the opening between forks with one large box.
	ForkPhysicsBody->SetRelativeLocation(FVector::ZeroVector); ForkPhysicsBody->SetBoxExtent(FVector(2.f, 2.f, 2.f));
	BodyVisual->SetRelativeLocation(FVector::ZeroVector);
	// Imported FBXs are already centimetre-correct. Do not reuse the BasicShapes cube scaling.
	BodyVisual->SetRelativeScale3D(FVector::OneVector); UnderframeVisual->SetRelativeScale3D(FVector::OneVector);
	MastAssembly->SetRelativeLocation(FVector(Dimensions.OverallLengthCm * .5f - 10.f, 0, -Dimensions.BodyHeightCm * .5f));
	MastOuterVisual->SetRelativeLocation(FVector(0, 0, Dimensions.MaximumLiftHeightCm * .5f));
	MastOuterVisual->SetRelativeScale3D(FVector::OneVector);
	MastInnerVisual->SetRelativeLocation(FVector(-8.f, 0, Dimensions.MaximumLiftHeightCm * .45f));
	MastInnerVisual->SetRelativeScale3D(FVector::OneVector);
	MastLiftVisual->SetRelativeLocation(FVector(-14.f, 0, Dimensions.MaximumLiftHeightCm * .38f));
	MastLiftVisual->SetRelativeScale3D(FVector::OneVector);
	LeftForkVisual->SetRelativeLocation(FVector(ForkMountForwardOffsetCm + Dimensions.ForkLengthCm * .5f, -30.f, Dimensions.ForkThicknessCm * .5f));
	RightForkVisual->SetRelativeLocation(FVector(ForkMountForwardOffsetCm + Dimensions.ForkLengthCm * .5f, 30.f, Dimensions.ForkThicknessCm * .5f));
	DriveWheelVisual->SetRelativeLocation(FVector(Dimensions.DriveWheelXcm, 0.f, Dimensions.DriveWheelRadiusCm - Dimensions.BodyHeightCm * .5f));
	LeftLoadWheelVisual->SetRelativeLocation(FVector(Dimensions.DriveWheelXcm + Dimensions.WheelbaseCm, Dimensions.LoadWheelLateralOffsetCm, Dimensions.LoadWheelRadiusCm - Dimensions.BodyHeightCm * .5f));
	RightLoadWheelVisual->SetRelativeLocation(FVector(Dimensions.DriveWheelXcm + Dimensions.WheelbaseCm, -Dimensions.LoadWheelLateralOffsetCm, Dimensions.LoadWheelRadiusCm - Dimensions.BodyHeightCm * .5f));
	DriveWheelVisual->SetRelativeScale3D(FVector::OneVector); LeftLoadWheelVisual->SetRelativeScale3D(FVector::OneVector); RightLoadWheelVisual->SetRelativeScale3D(FVector::OneVector);
	ReachVisual->SetRelativeLocation(FVector(0.f, 0.f, ReachVisualBaseHeightCm)); ReachVisual->SetRelativeScale3D(FVector::OneVector);
	ForkCarriageVisual->SetRelativeLocation(FVector(ForkMountForwardOffsetCm, 0.f, ForkCarriageBaseHeightCm)); ForkCarriageVisual->SetRelativeScale3D(FVector::OneVector);
	LeftForkVisual->SetRelativeScale3D(FVector::OneVector); RightForkVisual->SetRelativeScale3D(FVector::OneVector);
	ForkCollision->SetRelativeLocation(FVector(ForkMountForwardOffsetCm + Dimensions.ForkLengthCm * .5f, 0, Dimensions.ForkThicknessCm * .5f));
	ForkCollision->SetBoxExtent(FVector(Dimensions.ForkLengthCm * .5f, 35.f, Dimensions.ForkThicknessCm * .5f));
	for (const TPair<UBoxComponent*, float>& Tine : {TPair<UBoxComponent*, float>(LeftForkCollision, -30.f), TPair<UBoxComponent*, float>(RightForkCollision, 30.f)})
	{
		Tine.Key->SetRelativeLocation(FVector(ForkMountForwardOffsetCm + Dimensions.ForkLengthCm * .5f, Tine.Value, Dimensions.ForkThicknessCm * .5f));
		Tine.Key->SetBoxExtent(FVector(Dimensions.ForkLengthCm * .5f, Dimensions.ForkWidthCm * .5f, Dimensions.ForkThicknessCm * .5f));
	}
	for (const TPair<UBoxComponent*, float>& SupportLeg : {TPair<UBoxComponent*, float>(LeftSupportLegCollision, 57.f), TPair<UBoxComponent*, float>(RightSupportLegCollision, -57.f)})
	{
		SupportLeg.Key->SetRelativeLocation(FVector(48.f, SupportLeg.Value, -36.5f));
		SupportLeg.Key->SetBoxExtent(FVector(71.f, 10.f, 7.f));
	}
	UpdatePalletSensorSettings();
}

void AAutomatedForklift::ConfigureKinematicForkMechanism()
{
	// The chassis and all forklift mechanisms are kinematic C++ hierarchy.
	// Only the pallet remains a dynamic Chaos body. This eliminates pendulum
	// degrees of freedom without changing the visible, separately shaped forks.
	BodyCollision->SetSimulatePhysics(false);
	for (UBoxComponent* Proxy : {LiftPhysicsBody.Get(), ReachPhysicsBody.Get(), ForkPhysicsBody.Get()})
	{
		Proxy->SetSimulatePhysics(false);
		Proxy->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	}
	for (UPhysicsConstraintComponent* Constraint : {LiftConstraint.Get(), ReachConstraint.Get(), SideShiftConstraint.Get(), LeftForkFixedConstraint.Get(), RightForkFixedConstraint.Get()})
	{
		Constraint->TermComponentConstraint();
		Constraint->SetComponentTickEnabled(false);
	}
	LiftCarriage->AttachToComponent(MastAssembly, FAttachmentTransformRules::KeepRelativeTransform);
	ReachCarriage->AttachToComponent(LiftCarriage, FAttachmentTransformRules::KeepRelativeTransform);
	ForkCarriage->AttachToComponent(ReachCarriage, FAttachmentTransformRules::KeepRelativeTransform);
	for (UBoxComponent* Tine : {LeftForkCollision.Get(), RightForkCollision.Get()})
	{
		Tine->SetSimulatePhysics(false);
		Tine->SetEnableGravity(false);
		Tine->AttachToComponent(ForkCarriage, FAttachmentTransformRules::KeepRelativeTransform);
		Tine->SetCollisionProfileName(TEXT("BlockAll"));
		Tine->SetCollisionObjectType(ECC_WorldDynamic);
		Tine->SetCollisionEnabled(ECollisionEnabled::QueryAndPhysics);
		Tine->SetUseCCD(true);
	}
	ApplyDimensions();
	ConfigureLiftHeightReference();
	LiftCm = ReachCm = SideShiftCm = 0.f;
	bChaosConfigured = false;
	PalletSupportDebugStatus = TEXT("Pallet: dynamic Chaos contact only (no attachment)");
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_KINEMATIC_FORK_V7] Lift->Reach->Fork scene hierarchy active; dynamic fork constraints disabled; tine collision=QueryAndPhysics, pallet remains Chaos."));
}

void AAutomatedForklift::SetConstraintFramesAtPose(UPhysicsConstraintComponent* Constraint, UPrimitiveComponent* Body1, UPrimitiveComponent* Body2, const FTransform& JointWorld, const FVector& Frame2Offset)
{
	if (!Constraint || !Body1 || !Body2) return;
	const FQuat JointRotation = JointWorld.GetRotation();
	auto MakeLocalFrame = [&JointRotation](const UPrimitiveComponent* Body, const FVector& WorldLocation)
	{
		const FTransform& BodyWorld = Body->GetComponentTransform();
		return FTransform(BodyWorld.GetRotation().Inverse() * JointRotation, BodyWorld.InverseTransformPosition(WorldLocation));
	};
	Constraint->SetConstraintReferenceFrame(EConstraintFrame::Frame1, MakeLocalFrame(Body1, JointWorld.GetLocation()));
	const FVector Frame2WorldLocation = JointWorld.TransformPosition(Frame2Offset);
	Constraint->SetConstraintReferenceFrame(EConstraintFrame::Frame2, MakeLocalFrame(Body2, Frame2WorldLocation));
}

FVector AAutomatedForklift::GetConstraintFrameDelta(const UPhysicsConstraintComponent* Constraint, const UPrimitiveComponent* Body1, const UPrimitiveComponent* Body2) const
{
	if (!Constraint || !Body1 || !Body2) return FVector::ZeroVector;
	const FTransform Frame1World = Constraint->ConstraintInstance.GetRefFrame(EConstraintFrame::Frame1) * Body1->GetComponentTransform();
	const FTransform Frame2World = Constraint->ConstraintInstance.GetRefFrame(EConstraintFrame::Frame2) * Body2->GetComponentTransform();
	return Frame1World.InverseTransformPosition(Frame2World.GetLocation());
}

float AAutomatedForklift::GetForkTopHeightAboveGroundCm() const
{
	if (!BodyCollision || !LeftForkCollision || !RightForkCollision) return 0.f;
	const FVector GroundWorld = BodyCollision->GetComponentTransform().TransformPosition(FVector(0.f, 0.f, GroundReferenceLocalZcm));
	const FVector Up = BodyCollision->GetUpVector();
	const auto TopAlongTruckUp = [&Up, &GroundWorld](const UBoxComponent* Tine)
	{
		return FVector::DotProduct(Tine->GetComponentLocation() - GroundWorld, Up) + Tine->GetScaledBoxExtent().Z;
	};
	return FMath::Min(TopAlongTruckUp(LeftForkCollision), TopAlongTruckUp(RightForkCollision));
}

void AAutomatedForklift::ConfigureLiftHeightReference()
{
	// The existing floor-placement rule is body bottom + 2cm clearance. Keep
	// the reference in vehicle-local space so elevated Map1 geometry and actor
	// placement never change the measured fork height.
	GroundReferenceLocalZcm = -Dimensions.BodyHeightCm * .5f - 2.f;
	LowestForkTopHeightAboveGroundCm = GetForkTopHeightAboveGroundCm();
	const float LegacyMaximumForkTopCm = LowestForkTopHeightAboveGroundCm + Dimensions.MaximumLiftHeightCm;
	RequiredLiftStrokeCm = FMath::Max(0.f, MaximumForkTopHeightAboveGroundCm - LowestForkTopHeightAboveGroundCm);
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_HEIGHT_V4] groundLocalZ=%.2f lowestForkTop=%.2f legacyStroke=%.2f legacyForkTop=%.2f targetForkTop=%.2f requiredStroke=%.2f"),
		GroundReferenceLocalZcm, LowestForkTopHeightAboveGroundCm, Dimensions.MaximumLiftHeightCm, LegacyMaximumForkTopCm, MaximumForkTopHeightAboveGroundCm, RequiredLiftStrokeCm);
}

void AAutomatedForklift::UpdateMastVisuals(float ActualLiftCm)
{
	// Mesh pivots are based on the imported, lowest-pose assembly.  Move the
	// two telescopic stages at different ratios so the carriage never appears
	// detached while preserving their original FBX scales.
	const float ClampedLift = FMath::Clamp(ActualLiftCm, 0.f, RequiredLiftStrokeCm);
	    MastInnerVisual->SetRelativeLocation(FVector(-8.f, 0.f, Dimensions.MaximumLiftHeightCm * .45f + ClampedLift * .5f));
	MastLiftVisual->SetRelativeLocation(FVector(-14.f, 0.f, Dimensions.MaximumLiftHeightCm * .38f + ClampedLift));
}

void AAutomatedForklift::UpdatePalletSensorSettings()
{

	if (!PalletSensorCapture || !PalletSensorRenderTarget || !PalletSensorDepthCapture || !PalletSensorDepthRenderTarget) return;

	// ForkCarriage's local origin is the side-shifting carriage.  The drawing
	// offsets are referenced to physical fork/backrest geometry, so convert them
	// here instead of treating 19/6.3/2.6 as arbitrary local XYZ values.
	constexpr float BackrestPlaneLocalXcm = 20.f; // ForkCarriageVisual mount plane.
	const float ForkTopLocalZcm = Dimensions.ForkThicknessCm;
	const FVector CarriageLocalLocation(
		BackrestPlaneLocalXcm + FMath::Max(PalletSensorForwardOfBackrestCm, PalletSensorBackrestClearanceCm),
		PalletSensorLateralOffsetFromCenterCm,
		ForkTopLocalZcm + PalletSensorHeightAboveForkTopCm);
	PalletSensorCapture->SetRelativeLocation(CarriageLocalLocation);
	PalletSensorCapture->SetRelativeRotation(PalletSensorRelativeRotation);
	PalletSensorCapture->FOVAngle = PalletSensorFieldOfViewDeg;
	PalletSensorCapture->CaptureSource = ESceneCaptureSource::SCS_FinalColorLDR;
	const bool bLegacyProfile = bUseLegacyRgbCaptureProfile;
	const bool bManualExposure = bLegacyProfile || bPalletSensorUseManualExposure;
	PalletSensorCapture->PostProcessSettings.bOverride_AutoExposureMethod = true;
	PalletSensorCapture->PostProcessSettings.AutoExposureMethod = bManualExposure ? EAutoExposureMethod::AEM_Manual : EAutoExposureMethod::AEM_Histogram;
	PalletSensorCapture->PostProcessSettings.bOverride_AutoExposureBias = true;
	PalletSensorCapture->PostProcessSettings.AutoExposureBias = PalletSensorExposureBias;
	PalletSensorCapture->PostProcessSettings.bOverride_AutoExposureMinBrightness = !bManualExposure;
	PalletSensorCapture->PostProcessSettings.bOverride_AutoExposureMaxBrightness = !bManualExposure;
	PalletSensorCapture->PostProcessSettings.bOverride_AutoExposureSpeedUp = !bManualExposure;
	PalletSensorCapture->PostProcessSettings.bOverride_AutoExposureSpeedDown = !bManualExposure;
	if (!bManualExposure)
	{
		PalletSensorCapture->PostProcessSettings.AutoExposureMinBrightness = PalletSensorAutoExposureMinEV100;
		PalletSensorCapture->PostProcessSettings.AutoExposureMaxBrightness = PalletSensorAutoExposureMaxEV100;
		PalletSensorCapture->PostProcessSettings.AutoExposureSpeedUp = PalletSensorAutoExposureSpeedUp;
		PalletSensorCapture->PostProcessSettings.AutoExposureSpeedDown = PalletSensorAutoExposureSpeedDown;
	}
	PalletSensorCapture->PostProcessBlendWeight = 1.f;
	PalletSensorCapture->PostProcessSettings.bOverride_AutoExposureApplyPhysicalCameraExposure = !bLegacyProfile;
	PalletSensorCapture->PostProcessSettings.AutoExposureApplyPhysicalCameraExposure = false;
	// This is the meaningful pre-merge/current split: the committed old capture
	// explicitly disabled EyeAdaptation, while the corrected profile keeps it on
	// so Manual EV compensation reaches the renderer.
	PalletSensorCapture->ShowFlags.SetEyeAdaptation(!bLegacyProfile);
	PalletSensorCapture->ShowFlags.SetTonemapper(true);
	PalletSensorCapture->ShowFlags.SetPostProcessing(true);
	PalletSensorCapture->TextureTarget = PalletSensorRenderTarget;

	PalletSensorDepthCapture->SetRelativeLocation(CarriageLocalLocation);
	PalletSensorDepthCapture->SetRelativeRotation(PalletSensorRelativeRotation);
	PalletSensorDepthCapture->FOVAngle = PalletSensorFieldOfViewDeg;
	PalletSensorDepthCapture->CaptureSource = ESceneCaptureSource::SCS_SceneDepth;
	PalletSensorDepthCapture->TextureTarget = PalletSensorDepthRenderTarget;
#if WITH_EDITORONLY_DATA
	if (PalletSensorRenderTarget) PalletSensorRenderTarget->AssetImportData = nullptr;
	if (PalletSensorDepthRenderTarget) PalletSensorDepthRenderTarget->AssetImportData = nullptr;
#endif

	if (PalletSensorRenderTarget->SizeX != PalletSensorWidthPx || PalletSensorRenderTarget->SizeY != PalletSensorHeightPx || PalletSensorRenderTarget->GetFormat() != PF_B8G8R8A8)
	{
		PalletSensorRenderTarget->InitCustomFormat(PalletSensorWidthPx, PalletSensorHeightPx, PF_B8G8R8A8, false);
	}
	PalletSensorRenderTarget->RenderTargetFormat = RTF_RGBA8;
	PalletSensorRenderTarget->bForceLinearGamma = false;
	PalletSensorRenderTarget->TargetGamma = bLegacyProfile ? 0.f : 2.2f;

	if (PalletSensorDepthRenderTarget->SizeX != PalletSensorWidthPx || PalletSensorDepthRenderTarget->SizeY != PalletSensorHeightPx)
	{
		PalletSensorDepthRenderTarget->ResizeTarget(PalletSensorWidthPx, PalletSensorHeightPx);
	}

}

void AAutomatedForklift::SetupPlayerInputComponent(UInputComponent* Input)
{
	Super::SetupPlayerInputComponent(Input);
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_COLLISION_FIX_V2] SetupPlayerInputComponent forklift=%s input=%s; binding ForkliftMoveForward and raw K"), *GetName(), *GetNameSafe(Input));
	Input->BindAxis(TEXT("ForkliftMoveForward"), this, &AAutomatedForklift::Drive);
	Input->BindAxis(TEXT("ForkliftSteer"), this, &AAutomatedForklift::Steer);
	Input->BindAxis(TEXT("ForkliftLift"), this, &AAutomatedForklift::Lift);
	Input->BindAxis(TEXT("ForkliftReach"), this, &AAutomatedForklift::Reach);
	Input->BindAxis(TEXT("ForkliftSideShift"), this, &AAutomatedForklift::SideShift);
	Input->BindAxis(TEXT("ForkliftCameraYaw"), this, &AAutomatedForklift::CameraYaw);
	Input->BindAxis(TEXT("ForkliftCameraPitch"), this, &AAutomatedForklift::CameraPitch);
	Input->BindAxis(TEXT("ForkliftCameraZoom"), this, &AAutomatedForklift::CameraZoom);
	Input->BindAction(TEXT("ForkliftCameraOrbit"), IE_Pressed, this, &AAutomatedForklift::BeginCameraOrbit);
	Input->BindAction(TEXT("ForkliftCameraOrbit"), IE_Released, this, &AAutomatedForklift::EndCameraOrbit);
	Input->BindAction(TEXT("ForkliftCameraReset"), IE_Pressed, this, &AAutomatedForklift::ResetCamera);
	Input->BindAction(TEXT("ForkliftSpawnPallet"), IE_Pressed, this, &AAutomatedForklift::SpawnPallet);
	Input->BindAction(TEXT("ForkliftPalletInteract"), IE_Pressed, this, &AAutomatedForklift::InteractWithPallet);
	Input->BindKey(EKeys::K, IE_Pressed, this, &AAutomatedForklift::ToggleCollisionDebug);
	Input->BindKey(EKeys::Y, IE_Pressed, this, &AAutomatedForklift::ToggleFleetOperation);
	Input->BindKey(EKeys::T, IE_Pressed, this, &AAutomatedForklift::ToggleTrafficTestCart);
	Input->BindKey(EKeys::X, IE_Pressed, this, &AAutomatedForklift::ToggleManualEmergencyStop);
	Input->BindKey(EKeys::V, IE_Pressed, this, &AAutomatedForklift::TogglePalletSensorDisplay);
	Input->BindKey(EKeys::N, IE_Pressed, this, &AAutomatedForklift::TogglePalletSensorCapture);
	Input->BindKey(EKeys::O, IE_Pressed, this, &AAutomatedForklift::ToggleVisionDebugView);
	Input->BindKey(EKeys::Zero, IE_Pressed, this, &AAutomatedForklift::ToggleStatusHud);
	Input->BindKey(EKeys::Tab, IE_Pressed, this, &AAutomatedForklift::ToggleSelectionMapInput);

	Input->BindKey(EKeys::U, IE_Pressed, this, &AAutomatedForklift::ToggleDepthDebugView);
	Input->BindKey(EKeys::One, IE_Pressed, this, &AAutomatedForklift::LogSceneLightingAudit);
	Input->BindKey(EKeys::Two, IE_Pressed, this, &AAutomatedForklift::StartRgbExposureSweep);
	Input->BindKey(EKeys::Three, IE_Pressed, this, &AAutomatedForklift::ToggleRgbCaptureProfile);
	Input->BindKey(EKeys::Four, IE_Pressed, this, &AAutomatedForklift::TogglePalletSensorExposureMode);
	Input->BindKey(EKeys::Five, IE_Pressed, this, &AAutomatedForklift::CaptureRgbExposureReference);
	Input->BindKey(EKeys::P, IE_Pressed, this, &AAutomatedForklift::ToggleAutoApproachStraightDiagnostic);
	Input->BindKey(EKeys::J, IE_Pressed, this, &AAutomatedForklift::ToggleDetailedSensorDiagnostics);

	Input->BindKey(EKeys::I, IE_Pressed, this, &AAutomatedForklift::ToggleSensorOcclusionDiagnostic);
	Input->BindKey(EKeys::L, IE_Pressed, this, &AAutomatedForklift::ToggleLidarDebug);

	if (UForkliftSlamComponent* Slam = FindComponentByClass<UForkliftSlamComponent>())
	{
		Input->BindKey(EKeys::B, IE_Pressed, Slam, &UForkliftSlamComponent::ResetMap);
	}

	Input->BindKey(EKeys::M, IE_Pressed, this, &AAutomatedForklift::ToggleSlamMapDebug);


}

void AAutomatedForklift::ToggleTrafficTestCart()
{
	AFactoryPedestrian::ToggleWorkers(GetWorld());
}

void AAutomatedForklift::ToggleLegacyTrafficTestCart()
{
	if (IsValid(TrafficTestCart))
	{
		TrafficTestCart->Destroy();
		TrafficTestCart = nullptr;
		UE_LOG(LogTemp, Log, TEXT("[FACTORY_TRAFFIC_TEST] crossing cart removed"));
		if (GEngine) GEngine->AddOnScreenDebugMessage(-1, 2.f, FColor::Cyan, TEXT("교차 통행 테스트 카트 제거"));
		return;
	}
	if (!GetWorld()) return;
	const FVector Forward = GetActorForwardVector();
	const FVector Right = GetActorRightVector();
	const float FloorZ = GetActorLocation().Z - Dimensions.BodyHeightCm * .5f;
	const FVector SpawnLocation = GetActorLocation() + Forward * 700.f - Right * 400.f + FVector(0.f, 0.f, 100.f - Dimensions.BodyHeightCm * .5f);
	const FRotator SpawnRotation(0.f, GetActorRotation().Yaw, 0.f);
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	TrafficTestCart = GetWorld()->SpawnActor<AFactoryTrafficTestCart>(AFactoryTrafficTestCart::StaticClass(), SpawnLocation, SpawnRotation, Params);
	if (IsValid(TrafficTestCart))
	{
		SafetyInterlockStatus = TEXT("교차 통행 테스트 카트 운행 중");
		UE_LOG(LogTemp, Log, TEXT("[FACTORY_TRAFFIC_TEST] spawned relative to forklift at floorZ=%.1f"), FloorZ);
		if (GEngine) GEngine->AddOnScreenDebugMessage(-1, 3.f, FColor::Cyan, TEXT("테스트 카트가 지게차 앞을 왕복합니다. W로 접근해 안전 정지를 확인하세요."));
	}
}

void AAutomatedForklift::ToggleManualEmergencyStop()
{
	bManualEmergencyStopActive = !bManualEmergencyStopActive;
	if (bManualEmergencyStopActive)
	{
		StopNavigation();
		CancelAutoPickup(TEXT("비상 정지 입력(X)"), false);
		DriveInput = SteerInput = LiftInput = ReachInput = SideShiftInput = 0.f;
		AutoDriveInput = AutoSteerInput = AutoLiftInput = AutoReachInput = AutoSideShiftInput = 0.f;
		SafetyInterlockStatus = TEXT("비상 정지 활성 — X를 다시 눌러 해제");
	}
	else
	{
		SafetyInterlockStatus = TEXT("비상 정지 해제 — 주행 명령 대기");
	}
	UE_LOG(LogTemp, Warning, TEXT("[FACTORY_SAFETY] emergency stop %s"), bManualEmergencyStopActive ? TEXT("activated") : TEXT("released"));
	if (GEngine) GEngine->AddOnScreenDebugMessage(-1, 3.f,
		bManualEmergencyStopActive ? FColor::Red : FColor::Green,
		bManualEmergencyStopActive ? TEXT("비상 정지 활성 — X로 해제") : TEXT("비상 정지 해제"));
}

float AAutomatedForklift::ApplyFactorySafetyInterlocks(float RequestedSpeedCmPerSec, float DeltaSeconds)
{
	if (bManualEmergencyStopActive)
	{
		SafetyInterlockStatus = TEXT("비상 정지 활성 — X를 다시 눌러 해제");
	}
	else if (!BodyCollision || !GetWorld())
	{
		SafetyInterlockStatus = TEXT("안전 감시 대기");
	}
	else
	{
		SafetyInterlockStatus = TEXT("안전 감시 정상");
		SafetyClearPathHoldRemainingSeconds = FMath::Max(0.f, SafetyClearPathHoldRemainingSeconds - DeltaSeconds);
		const float DirectionSign = !FMath::IsNearlyZero(RequestedSpeedCmPerSec)
			? FMath::Sign(RequestedSpeedCmPerSec) : FMath::Sign(CurrentForwardSpeedCmPerSec);
		if (FMath::IsNearlyZero(DirectionSign))
		{
			SafetyInterlockStatus = TEXT("안전 감시 정상");
		}
		else
		{
			const FVector TravelDirection = GetActorForwardVector() * DirectionSign;
			const FVector BodyExtent = BodyCollision->GetScaledBoxExtent();
			const float Speed = FMath::Abs(CurrentForwardSpeedCmPerSec);
			const float Brake = FMath::Max(1.f, FMath::Min(BrakeDecelerationCmPerSec2, GroundFrictionCoefficient * 980.f));
			// Other vehicles and people can move toward us even while stopped.
			const float LookAheadCm = FMath::Max(180.f,
				FMath::Square(Speed) / (2.f * Brake) + Speed * SafetyReactionTimeSeconds + SafetyStoppingMarginCm);
			FCollisionObjectQueryParams ObjectTypes;
			ObjectTypes.AddObjectTypesToQuery(ECC_WorldDynamic);
			ObjectTypes.AddObjectTypesToQuery(ECC_PhysicsBody);
			ObjectTypes.AddObjectTypesToQuery(ECC_Pawn);
			FCollisionObjectQueryParams StaticObjectTypes;
			StaticObjectTypes.AddObjectTypesToQuery(ECC_WorldStatic);
			FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(FactoryTrafficSafetyEnvelope), false, this);
			TArray<UBoxComponent*> SafetyParts = { BodyCollision.Get(), LeftSupportLegCollision.Get(), RightSupportLegCollision.Get(),
				LeftMastRailCollision.Get(), RightMastRailCollision.Get(), MastTopCrossbarCollision.Get(), ForkBackrestCollision.Get(),
				LeftForkCollision.Get(), RightForkCollision.Get() };
			GetSupportedPalletShapes(SafetyParts);
			TArray<FOverlapResult> NearbyOverlaps;
			AActor* BlockingTraffic = nullptr;
			for (const UBoxComponent* Part : SafetyParts)
			{
				if (!Part) continue;
				FVector PartExtent = Part->GetScaledBoxExtent();
				PartExtent.X += LookAheadCm * .5f;
				PartExtent.Y += SafetyFootprintMarginCm;
				FQuat PartRotation = Part->GetComponentQuat();
				if (DirectionSign < 0.f) PartRotation = FQuat(FVector::UpVector, PI) * PartRotation;
				const FVector PartQueryCenter = Part->GetComponentLocation() + TravelDirection * (LookAheadCm * .5f);
				NearbyOverlaps.Reset();
				GetWorld()->OverlapMultiByObjectType(NearbyOverlaps, PartQueryCenter, PartRotation, ObjectTypes,
					FCollisionShape::MakeBox(PartExtent), QueryParams);
				for (const FOverlapResult& Overlap : NearbyOverlaps)
				{
					AActor* Other = Overlap.GetActor();
					if (!Other || Other == this || Cast<APallet>(Other) || Cast<AWoodPallet>(Other)) continue;
					if (Cast<AAutomatedForklift>(Other))
					{
						// The safety envelope includes the current footprint as well as
						// its forward extension. A truck wholly behind this part along
						// the travel direction cannot block motion away from it.
						FVector OtherCenter, OtherExtent;
						Other->GetActorBounds(true, OtherCenter, OtherExtent);
						const FVector PartExtentWorld = Part->Bounds.BoxExtent;
						const FVector DirectionAbs = TravelDirection.GetAbs();
						const float OtherRadius = FVector::DotProduct(OtherExtent, DirectionAbs);
						const float PartRadius = FVector::DotProduct(PartExtentWorld, DirectionAbs);
						if (FVector::DotProduct(OtherCenter - Part->GetComponentLocation(), TravelDirection) + OtherRadius < -PartRadius - 1.f)
							continue;
					}
					BlockingTraffic = Other;
					break;
				}
				if (BlockingTraffic) break;
			}
			AActor* BlockingStaticObstacle = nullptr;
			FString BlockingStaticPart;
			FVector BlockingStaticPoint = FVector::ZeroVector;
			bool bEnteringFleetProtectedRegion = false;
			if (FleetId > 0 && bFleetProtectedRegionActive)
			{
				const FBox ProtectedEnvelope = FleetProtectedRegion.ExpandBy(FVector(BodyExtent.X, BodyExtent.Y, BodyExtent.Z));
				const FVector ProbePoint = GetActorLocation() + TravelDirection * (LookAheadCm + BodyExtent.X);
				bEnteringFleetProtectedRegion = !ProtectedEnvelope.IsInside(GetActorLocation()) && ProtectedEnvelope.IsInside(ProbePoint);
			}
			if (!BlockingTraffic)
			{
				// Rack insertion is deliberately a slow, swept motion toward the
				// selected shelf. A normal driving lookahead sees its beam and
				// repeatedly stops the truck before the load can be set down.
				// The actual body, forks and carried load still sweep each step.
				const float StaticMarginCm = FMath::Min(SafetyStaticClearanceCm, FMath::Max(15.f, Speed * .5f));
				const float StaticLookAheadCm = (RackDropPhase == ERackDropPhase::Insert || AutoPickupState == EAutoPickupState::Inserting)
					? 5.f : FMath::Square(Speed) / (2.f * Brake) + Speed * SafetyReactionTimeSeconds + StaticMarginCm;
				for (const UBoxComponent* Part : SafetyParts)
				{
					if (!Part) continue;
					FHitResult StaticHit;
					const FVector SweepDelta = TravelDirection * StaticLookAheadCm;
					FQuat PartRotation = Part->GetComponentQuat();
					if (DirectionSign < 0.f) PartRotation = FQuat(FVector::UpVector, PI) * PartRotation;
					if (!GetWorld()->SweepSingleByObjectType(StaticHit, Part->GetComponentLocation(),
						Part->GetComponentLocation() + SweepDelta, PartRotation, StaticObjectTypes,
						FCollisionShape::MakeBox(Part->GetScaledBoxExtent()), QueryParams) || !StaticHit.bBlockingHit)
						continue;
					if (StaticHit.bStartPenetrating && !IsMovementDeeperIntoInitialOverlap(StaticHit, SweepDelta)) continue;
					BlockingStaticObstacle = StaticHit.GetActor();
					BlockingStaticPart = Part->GetName();
					BlockingStaticPoint = StaticHit.ImpactPoint;
					break;
				}
			}

			if (bEnteringFleetProtectedRegion)
			{
				SafetyInterlockStatus = TEXT("D-20 배송 통로 우선권: 순찰 차량 대기");
				SafetyClearPathHoldRemainingSeconds = SafetyClearPathHoldSeconds;
				RequestedSpeedCmPerSec = 0.f;
			}
			else if (BlockingTraffic)
			{
				SafetyInterlockStatus = FString::Printf(TEXT("통행 양보 정지: %s"), *GetNameSafe(BlockingTraffic));
				SafetyClearPathHoldRemainingSeconds = SafetyClearPathHoldSeconds;
				RequestedSpeedCmPerSec = 0.f;
			}
			else if (BlockingStaticObstacle)
			{
				SafetyInterlockStatus = FString::Printf(TEXT("정적 장애물 안전 정지: %s"), *GetNameSafe(BlockingStaticObstacle));
				if (SafetyInterlockStatus != LastLoggedSafetyInterlockStatus)
					UE_LOG(LogTemp, Warning, TEXT("[RACK_BLOCK] vehicle=%d part=%s actor=%s hit=%s at=%s truck=%s yaw=%.1f direction=%.0f speed=%.1f"), FleetId + 1, *BlockingStaticPart, *GetNameSafe(BlockingStaticObstacle), *BlockingStaticPoint.ToString(), *BlockingStaticObstacle->GetActorLocation().ToString(), *GetActorLocation().ToString(), GetActorRotation().Yaw, DirectionSign, Speed);
				SafetyClearPathHoldRemainingSeconds = SafetyClearPathHoldSeconds;
				RequestedSpeedCmPerSec = 0.f;
			}
			else if (SafetyClearPathHoldRemainingSeconds > 0.f)
			{
				SafetyInterlockStatus = TEXT("재출발 대기: 경로 비움 확인 중");
				RequestedSpeedCmPerSec = 0.f;
			}
			else
			{
				const FVector ProbePoint = GetActorLocation() + TravelDirection * (LookAheadCm + BodyExtent.X);
				const float FootprintExpansion = FMath::Max(BodyExtent.X, BodyExtent.Y) + SafetyFootprintMarginCm;
				float ZoneSpeedLimit = TNumericLimits<float>::Max();
				FString ActiveZoneLabel;
				for (TActorIterator<AForkliftSafetyZone> It(GetWorld()); It; ++It)
				{
					const AForkliftSafetyZone* Zone = *It;
					if (!Zone) continue;
					const bool bNearZone = Zone->ContainsPointExpanded(GetActorLocation(), FootprintExpansion) ||
						Zone->ContainsPointExpanded(ProbePoint, FootprintExpansion);
					if (!bNearZone) continue;
					if (Zone->GetZoneType() == EForkliftSafetyZoneType::NoEntry)
					{
						SafetyInterlockStatus = FString::Printf(TEXT("진입 금지 구역 정지: %s"), *Zone->GetZoneLabel());
						RequestedSpeedCmPerSec = 0.f;
						break;
					}
					ZoneSpeedLimit = FMath::Min(ZoneSpeedLimit, Zone->GetMaximumSpeedCmPerSec());
					ActiveZoneLabel = Zone->GetZoneLabel();
				}
				if (RequestedSpeedCmPerSec != 0.f && ZoneSpeedLimit < TNumericLimits<float>::Max())
				{
					RequestedSpeedCmPerSec = FMath::Sign(RequestedSpeedCmPerSec) * FMath::Min(FMath::Abs(RequestedSpeedCmPerSec), ZoneSpeedLimit);
					SafetyInterlockStatus = FString::Printf(TEXT("속도 제한 구역: %s (최대 %.0f cm/s)"), *ActiveZoneLabel, ZoneSpeedLimit);
				}
				else if (RequestedSpeedCmPerSec == 0.f && SafetyInterlockStatus.IsEmpty())
				{
					SafetyInterlockStatus = TEXT("안전 감시 정상");
				}
			}
		}
	}

	if (SafetyInterlockStatus != LastLoggedSafetyInterlockStatus)
	{
		UE_LOG(LogTemp, Display, TEXT("[FACTORY_SAFETY] %s"), *SafetyInterlockStatus);
		LastLoggedSafetyInterlockStatus = SafetyInterlockStatus;
	}
	if (DeltaSeconds <= 0.f) return 0.f;
	return RequestedSpeedCmPerSec;
}
#if 0 // duplicate input implementation from the pre-navigation merge branch
void AAutomatedForklift::LogInputInvocation(const TCHAR* InputName, float Value)
{
	if (!GetWorld() || FMath::IsNearlyZero(Value)) return;
	const float Now = GetWorld()->GetTimeSeconds();
	if (Now - LastInputLogTime >= .25f)
	{
		LastInputLogTime = Now;
		UE_LOG(LogTemp, Warning, TEXT("[R16HD_COLLISION_FIX_V2] Input invoked: forklift=%s input=%s value=%.3f carried=%s lift=%.2f actorLocation=%s"),
			*GetName(), InputName, Value, *GetNameSafe(CarriedPallet), LiftCm, *GetActorLocation().ToString());
	}
}

void AAutomatedForklift::Drive(float V) { if (!FMath::IsNearlyZero(V) && AutoPickupState > EAutoPickupState::Idle && AutoPickupState < EAutoPickupState::Complete) CancelAutoPickup(TEXT("수동 전후진 입력"), false); DriveInput = V; LogInputInvocation(TEXT("ForkliftMoveForward(W/S)"), V); } void AAutomatedForklift::Steer(float V) { if (!FMath::IsNearlyZero(V) && AutoPickupState > EAutoPickupState::Idle && AutoPickupState < EAutoPickupState::Complete) CancelAutoPickup(TEXT("수동 조향 입력"), false); SteerInput = V; }
void AAutomatedForklift::Lift(float V) { if (!FMath::IsNearlyZero(V) && AutoPickupState > EAutoPickupState::Idle && AutoPickupState < EAutoPickupState::Complete) CancelAutoPickup(TEXT("수동 인양 입력"), false); LiftInput = V; LogInputInvocation(TEXT("ForkliftLift(E/Q)"), V); }
void AAutomatedForklift::Reach(float V) { if (!FMath::IsNearlyZero(V) && AutoPickupState > EAutoPickupState::Idle && AutoPickupState < EAutoPickupState::Complete) CancelAutoPickup(TEXT("수동 리치 입력"), false); ReachInput = V; LogInputInvocation(TEXT("ForkliftReach(R/F)"), V); }
void AAutomatedForklift::SideShift(float V) { if (!FMath::IsNearlyZero(V) && AutoPickupState > EAutoPickupState::Idle && AutoPickupState < EAutoPickupState::Complete) CancelAutoPickup(TEXT("수동 좌우 이동 입력"), false); SideShiftInput = V; LogInputInvocation(TEXT("ForkliftSideShift(Z/C)"), V); }

void AAutomatedForklift::Drive(float V) { if (!FMath::IsNearlyZero(V) && bNavigationActive) StopNavigation(); if (!FMath::IsNearlyZero(V) && AutoPickupState > EAutoPickupState::Idle && AutoPickupState < EAutoPickupState::Complete) CancelAutoPickup(TEXT("수동 전후진 입력"), false); DriveInput = V; LogInputInvocation(TEXT("ForkliftMoveForward(W/S)"), V); } void AAutomatedForklift::Steer(float V) { if (!FMath::IsNearlyZero(V) && bNavigationActive) StopNavigation(); if (!FMath::IsNearlyZero(V) && AutoPickupState > EAutoPickupState::Idle && AutoPickupState < EAutoPickupState::Complete) CancelAutoPickup(TEXT("수동 조향 입력"), false); SteerInput = V; }
void AAutomatedForklift::Lift(float V) { if (!FMath::IsNearlyZero(V) && bNavigationActive) StopNavigation(); if (!FMath::IsNearlyZero(V) && AutoPickupState > EAutoPickupState::Idle && AutoPickupState < EAutoPickupState::Complete) CancelAutoPickup(TEXT("수동 인양 입력"), false); LiftInput = V; LogInputInvocation(TEXT("ForkliftLift(E/Q)"), V); }
void AAutomatedForklift::Reach(float V) { if (!FMath::IsNearlyZero(V) && bNavigationActive) StopNavigation(); if (!FMath::IsNearlyZero(V) && AutoPickupState > EAutoPickupState::Idle && AutoPickupState < EAutoPickupState::Complete) CancelAutoPickup(TEXT("수동 리치 입력"), false); ReachInput = V; LogInputInvocation(TEXT("ForkliftReach(R/F)"), V); }
void AAutomatedForklift::SideShift(float V) { if (!FMath::IsNearlyZero(V) && bNavigationActive) StopNavigation(); if (!FMath::IsNearlyZero(V) && AutoPickupState > EAutoPickupState::Idle && AutoPickupState < EAutoPickupState::Complete) CancelAutoPickup(TEXT("수동 좌우 이동 입력"), false); SideShiftInput = V; LogInputInvocation(TEXT("ForkliftSideShift(Z/C)"), V); }

#endif
void AAutomatedForklift::LogInputInvocation(const TCHAR* InputName, float Value)
{
	if (!GetWorld() || FMath::IsNearlyZero(Value)) return;
	const float Now = GetWorld()->GetTimeSeconds();
	if (Now - LastInputLogTime >= .25f)
	{
		LastInputLogTime = Now;
		UE_LOG(LogTemp, Warning, TEXT("[R16HD_INPUT] forklift=%s input=%s value=%.3f carried=%s lift=%.2f"), *GetName(), InputName, Value, *GetNameSafe(CarriedPallet), LiftCm);
	}
}
void AAutomatedForklift::Drive(float Value) { if (!FMath::IsNearlyZero(Value) && bNavigationActive) StopNavigation(); if (!FMath::IsNearlyZero(Value) && IsAutoPickupMotionActive()) CancelAutoPickup(TEXT("manual drive input"), false); DriveInput = Value; LogInputInvocation(TEXT("ForkliftMoveForward(W/S)"), Value); }
void AAutomatedForklift::Steer(float Value) { if (!FMath::IsNearlyZero(Value) && bNavigationActive) StopNavigation(); if (!FMath::IsNearlyZero(Value) && IsAutoPickupMotionActive()) CancelAutoPickup(TEXT("manual steering input"), false); SteerInput = Value; }
void AAutomatedForklift::Lift(float Value) { if (!FMath::IsNearlyZero(Value) && bNavigationActive) StopNavigation(); if (!FMath::IsNearlyZero(Value) && IsAutoPickupMotionActive()) CancelAutoPickup(TEXT("manual lift input"), false); if (!FMath::IsNearlyZero(Value)) bTransportHeightAdjusted = false; LiftInput = Value; LogInputInvocation(TEXT("ForkliftLift(E/Q)"), Value); }
void AAutomatedForklift::Reach(float Value) { if (!FMath::IsNearlyZero(Value) && bNavigationActive) StopNavigation(); if (!FMath::IsNearlyZero(Value) && IsAutoPickupMotionActive()) CancelAutoPickup(TEXT("manual reach input"), false); ReachInput = Value; LogInputInvocation(TEXT("ForkliftReach(R/F)"), Value); }
void AAutomatedForklift::SideShift(float Value) { if (!FMath::IsNearlyZero(Value) && bNavigationActive) StopNavigation(); if (!FMath::IsNearlyZero(Value) && IsAutoPickupMotionActive()) CancelAutoPickup(TEXT("manual side-shift input"), false); SideShiftInput = Value; LogInputInvocation(TEXT("ForkliftSideShift(Z/C)"), Value); }

void AAutomatedForklift::BeginCameraOrbit() { bCameraOrbiting = true; }
void AAutomatedForklift::EndCameraOrbit() { bCameraOrbiting = false; }
void AAutomatedForklift::ResetCamera() { CameraPitchDeg = -24.f; CameraYawDeg = -35.f; CameraDistanceCm = 700.f; CameraBoom->SetRelativeRotation(FRotator(CameraPitchDeg, CameraYawDeg, 0.f)); CameraBoom->TargetArmLength = CameraDistanceCm; }
static AAutomatedForklift* ViewedSensorInputTarget(AAutomatedForklift* Controlled)
{
	if (const APlayerController* Controller = Cast<APlayerController>(Controlled->GetController()))
		if (AAutomatedForklift* Viewed = Cast<AAutomatedForklift>(Controller->GetViewTarget()); IsValid(Viewed)) return Viewed;
	return Controlled;
}
void AAutomatedForklift::ToggleCollisionDebug()
{
	if (AAutomatedForklift* Viewed = ViewedSensorInputTarget(this); Viewed != this) { Viewed->ToggleCollisionDebug(); return; }
	bCollisionDebugVisible = !bCollisionDebugVisible;
	if (NavigationSensor) NavigationSensor->bDebugVisible = bCollisionDebugVisible;
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_COLLISION_FIX_V2] K ToggleCollisionDebug invoked: forklift=%s debugVisible=%d tickEnabled=%d"), *GetName(), bCollisionDebugVisible, IsActorTickEnabled());
	if (GEngine) GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this), 2.f, bCollisionDebugVisible ? FColor::Green : FColor::Silver,
		bCollisionDebugVisible ? TEXT("Forklift collision debug: ON") : TEXT("Forklift collision debug: OFF"));
}
int32 AAutomatedForklift::GetPalletSensorDisplayMode() const { return PalletSensorDisplayMode; }
bool AAutomatedForklift::IsStatusHudVisible() const { return bStatusHudVisible; }
FString AAutomatedForklift::GetLastRgbCaptureSettings() const { return LastRgbCaptureSettings; }

void AAutomatedForklift::TogglePalletSensorDisplay()
{
	if (AAutomatedForklift* Viewed = ViewedSensorInputTarget(this); Viewed != this) { Viewed->TogglePalletSensorDisplay(); return; }
	// V owns one paired RGB+Depth preview.  A merge left a second 0/1/2 mode
	// increment below this binary toggle, which turned 0 -> 2 and 1 -> 2 so the
	// HUD could never return to its LiDAR/SLAM-only base view.
	PalletSensorDisplayMode = PalletSensorDisplayMode == 0 ? 1 : 0;
	if (PalletSensorDisplayMode != 0)
	{
		VisionDebugViewMode = 0;
		LastVisionDebugViewStatus = FString::Printf(TEXT("V key: RGB Render Target source, capture cycle %d"), SensorFrameId);
		bVisionDebugViewChangedByOInput = true;
	}
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_SENSOR] V paired RGB+Depth preview=%s captureActive=%d"),
		PalletSensorDisplayMode != 0 ? TEXT("ON") : TEXT("OFF"), bPalletSensorCaptureActive);
}
void AAutomatedForklift::TogglePalletSensorCapture()
{
	if (AAutomatedForklift* Viewed = ViewedSensorInputTarget(this); Viewed != this) { Viewed->TogglePalletSensorCapture(); return; }
	bPalletSensorCaptureActive = !bPalletSensorCaptureActive;
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_SENSOR] N capture active=%d displayMode=%d"), bPalletSensorCaptureActive, PalletSensorDisplayMode);
}
void AAutomatedForklift::ToggleVisionDebugView()
{
	if (AAutomatedForklift* Viewed = ViewedSensorInputTarget(this); Viewed != this) { Viewed->ToggleVisionDebugView(); return; }
	const int32 PreviousMode = VisionDebugViewMode;
	VisionDebugViewMode = (VisionDebugViewMode + 1) % 6;
	bVisionDebugViewChangedByOInput = true;
	LastVisionDebugViewStatus = FString::Printf(TEXT("O key: mode %d -> %d (%s), capture cycle %d, vision frame %d"), PreviousMode, VisionDebugViewMode, *GetVisionDebugViewName(), SensorFrameId, LastVisionFrameNumber);
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_VISION] %s"), *LastVisionDebugViewStatus);
}
FString AAutomatedForklift::GetVisionDebugViewName() const
{
	switch (VisionDebugViewMode)
	{
	case 0: return TEXT("RGB Render Target source");
	case 1: return TEXT("colour-region mask");
	case 2: return TEXT("RGB body mask");
	case 3: return TEXT("depth-refined body mask");
	case 4: return TEXT("opening-components mask");
	case 5: return TEXT("CPU RGB readback");
	default: return TEXT("unknown");
	}
}
void AAutomatedForklift::ToggleDepthDebugView()
{
	if (AAutomatedForklift* Viewed = ViewedSensorInputTarget(this); Viewed != this) { Viewed->ToggleDepthDebugView(); return; }
	DepthDebugViewMode = (DepthDebugViewMode + 1) % 4;
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_RGBD] U depth view=%d (0=close grey, 1=close colour, 2=wide grey, 3=wide colour)"), DepthDebugViewMode);
}
void AAutomatedForklift::StartRgbExposureSweep()
{
	if (!PalletSensorCapture || !bPalletSensorCaptureActive)
	{
		RgbExposureDiagnosticStatus = TEXT("2: capture unavailable/disabled");
		UE_LOG(LogTemp, Warning, TEXT("[R16HD_RGB] exposure sweep not started: RGB capture is unavailable or disabled"));
		return;
	}
	if (bRgbExposureSweepActive)
	{
		RgbExposureDiagnosticStatus = TEXT("2: exposure capture already running");
		UE_LOG(LogTemp, Warning, TEXT("[R16HD_RGB] exposure sweep is already in progress"));
		return;
	}
	// Key 2 is the corrected/current-profile experiment.  Do not silently run a
	// legacy compatibility capture and label its output as current evidence.
	if (bUseLegacyRgbCaptureProfile)
	{
		bUseLegacyRgbCaptureProfile = false;
		UpdatePalletSensorSettings();
		UE_LOG(LogTemp, Warning, TEXT("[R16HD_RGB] exposure sweep forced corrected/current capture profile"));
	}
	bRgbExposureSweepActive = true;
	bRgbExposureSweepPreviousManual = bPalletSensorUseManualExposure;
	RgbExposureSweepPreviousBias = PalletSensorExposureBias;
	RgbExposureSweepStage = 0;
	RgbExposureSweepPendingCaptureId = -1;
	VisionProcessElapsed = VisionProcessIntervalSeconds;
	RgbExposureDiagnosticStatus = TEXT("2: EV comparison 0/5 (current corrected profile) -> Saved/RgbExposureSweep");
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_RGB] 2 exposure sweep started: EV -4, -2, 0, +2, +4; artifacts will be written to Saved/RgbExposureSweep"));
}
void AAutomatedForklift::ToggleRgbCaptureProfile()
{
	if (bRgbExposureSweepActive)
	{
		RgbExposureDiagnosticStatus = TEXT("3: profile change held until EV comparison completes");
		UE_LOG(LogTemp, Warning, TEXT("[R16HD_RGB] capture profile toggle ignored while exposure sweep is active"));
		return;
	}
	bUseLegacyRgbCaptureProfile = !bUseLegacyRgbCaptureProfile;
	UpdatePalletSensorSettings();
	RgbExposureDiagnosticStatus = FString::Printf(TEXT("3: capture profile=%s; use 2 to compare EV frames"), bUseLegacyRgbCaptureProfile ? TEXT("legacy pre-merge") : TEXT("current corrected"));
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_RGB] 3 capture profile=%s"), bUseLegacyRgbCaptureProfile ? TEXT("legacy pre-merge") : TEXT("current corrected"));
}
void AAutomatedForklift::TogglePalletSensorExposureMode()
{
	if (bRgbExposureSweepActive)
	{
		RgbExposureDiagnosticStatus = TEXT("4: exposure mode change held until EV comparison completes");
		return;
	}
	bPalletSensorUseManualExposure = !bPalletSensorUseManualExposure;
	UpdatePalletSensorSettings();
	RgbExposureDiagnosticStatus = bPalletSensorUseManualExposure
		? TEXT("4: sensor exposure=manual fixed EV")
		: FString::Printf(TEXT("4: sensor exposure=bounded histogram EV100 %.1f..%.1f, speeds %.1f/%.1f"), PalletSensorAutoExposureMinEV100, PalletSensorAutoExposureMaxEV100, PalletSensorAutoExposureSpeedUp, PalletSensorAutoExposureSpeedDown);
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_RGB] %s"), *RgbExposureDiagnosticStatus);
}
void AAutomatedForklift::CaptureRgbExposureReference()
{
	if (!PalletSensorCapture || !bPalletSensorCaptureActive || bRgbExposureSweepActive || RgbReferenceCapturePendingId > 0)
	{
		RgbExposureDiagnosticStatus = TEXT("5: reference capture unavailable or already pending");
		return;
	}
	RgbReferenceCaptureLabel = bPalletSensorUseManualExposure ? TEXT("manual-reference") : TEXT("bounded-auto-reference");
	RgbReferenceCapturePendingId = 0; // capture on the next normal sensor cycle
	RgbExposureDiagnosticStatus = FString::Printf(TEXT("5: saving current %s exposure reference"), *RgbReferenceCaptureLabel);
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_RGB] %s"), *RgbExposureDiagnosticStatus);
}
void AAutomatedForklift::LogSceneLightingAudit()
{
	if (!GetWorld()) return;
	RgbExposureDiagnosticStatus = TEXT("1: lighting/camera audit written to Output Log");
	int32 LightCount = 0;
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_LIGHT_AUDIT] world=%s begin"), *GetWorld()->GetMapName());
	for (TActorIterator<ALight> It(GetWorld()); It; ++It)
	{
		const ALight* Light = *It;
		const ULightComponent* Component = Light ? Light->GetLightComponent() : nullptr;
		++LightCount;
		UE_LOG(LogTemp, Warning, TEXT("[R16HD_LIGHT_AUDIT] light[%d] class=%s name=%s loc=%s intensity=%.3f visible=%d"),
			LightCount, *GetNameSafe(Light ? Light->GetClass() : nullptr), *GetNameSafe(Light),
			Light ? *Light->GetActorLocation().ToString() : TEXT("(none)"), Component ? Component->Intensity : -1.f,
			Component ? Component->IsVisible() : 0);
	}
	int32 VolumeCount = 0;
	for (TActorIterator<APostProcessVolume> It(GetWorld()); It; ++It)
	{
		const APostProcessVolume* Volume = *It;
		const FPostProcessSettings& Settings = Volume->Settings;
		++VolumeCount;
		UE_LOG(LogTemp, Warning, TEXT("[R16HD_LIGHT_AUDIT] pp[%d] name=%s unbound=%d priority=%.2f blend=%.2f radius=%.1f AEoverride=%d method=%d biasOverride=%d bias=%.2f physicalOverride=%d physical=%d"),
			VolumeCount, *GetNameSafe(Volume), Volume->bUnbound, Volume->Priority, Volume->BlendWeight, Volume->BlendRadius,
			Settings.bOverride_AutoExposureMethod, static_cast<int32>(Settings.AutoExposureMethod),
			Settings.bOverride_AutoExposureBias, Settings.AutoExposureBias,
			Settings.bOverride_AutoExposureApplyPhysicalCameraExposure, Settings.AutoExposureApplyPhysicalCameraExposure);
	}
	const FPostProcessSettings* SensorPP = PalletSensorCapture ? &PalletSensorCapture->PostProcessSettings : nullptr;
	const FPostProcessSettings* MainPP = FollowCamera ? &FollowCamera->PostProcessSettings : nullptr;
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_LIGHT_AUDIT] totals lights=%d postprocessVolumes=%d; sensor blend=%.2f source=%d method=%d bias=%.2f physical=%d FOV=%.1f RT=%s; mainCamera blend=%.2f method=%d bias=%.2f physical=%d FOV=%.1f"),
		LightCount, VolumeCount, PalletSensorCapture ? PalletSensorCapture->PostProcessBlendWeight : -1.f,
		PalletSensorCapture ? static_cast<int32>(PalletSensorCapture->CaptureSource) : -1,
		SensorPP ? static_cast<int32>(SensorPP->AutoExposureMethod) : -1,
		SensorPP ? SensorPP->AutoExposureBias : 0.f,
		SensorPP ? SensorPP->AutoExposureApplyPhysicalCameraExposure : 0,
		PalletSensorCapture ? PalletSensorCapture->FOVAngle : -1.f,
		PalletSensorRenderTarget ? *PalletSensorRenderTarget->GetName() : TEXT("missing"),
		FollowCamera ? FollowCamera->PostProcessBlendWeight : -1.f,
		MainPP ? static_cast<int32>(MainPP->AutoExposureMethod) : -1,
		MainPP ? MainPP->AutoExposureBias : 0.f,
		MainPP ? MainPP->AutoExposureApplyPhysicalCameraExposure : 0,
		FollowCamera ? FollowCamera->FieldOfView : -1.f);
}
void AAutomatedForklift::ApplyFactoryRectLightCalibration()
{
	if (!bApplyFactoryRectLightOneStopCalibration || !GetWorld() || !GetWorld()->GetMapName().Contains(TEXT("Factory"))) return;
	int32 AppliedCount = 0;
	for (TActorIterator<ARectLight> It(GetWorld()); It; ++It)
	{
		ARectLight* RectLight = *It;
		ULightComponent* Component = RectLight ? RectLight->GetLightComponent() : nullptr;
		if (!Component) continue;
		Component->SetIntensity(FactoryRectLightCalibratedIntensity);
		++AppliedCount;
	}
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_FACTORY_LIGHT] applied RectLight calibration: %d lights -> %.0f (Factory only)"), AppliedCount, FactoryRectLightCalibratedIntensity);
}
void AAutomatedForklift::ToggleDetailedSensorDiagnostics()
{
	bDetailedSensorDiagnostics = !bDetailedSensorDiagnostics;
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_VISION] J detailed HUD=%d"), bDetailedSensorDiagnostics);
}
void AAutomatedForklift::ToggleStatusHud()
{
	bStatusHudVisible = !bStatusHudVisible;
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_HUD] 0 status HUD=%s (sensor capture/control unchanged)"), bStatusHudVisible ? TEXT("visible") : TEXT("hidden"));
}
void AAutomatedForklift::ToggleSelectionMapInput()
{
	if (AForkliftPlayerController* PC = Cast<AForkliftPlayerController>(GetController())) PC->ToggleSelectionMap();
}
void AAutomatedForklift::ToggleAutoApproachStraightDiagnostic()
{
	bAutoApproachStraightDiagnostic = !bAutoApproachStraightDiagnostic;
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_AUTO_APPROACH] straight-diagnostic=%d (P); approach steering is %s"), bAutoApproachStraightDiagnostic, bAutoApproachStraightDiagnostic ? TEXT("disabled") : TEXT("enabled"));
}
void AAutomatedForklift::ToggleSensorOcclusionDiagnostic()
{
	bSensorOcclusionDiagnosticHideForks = !bSensorOcclusionDiagnosticHideForks;
	if (!PalletSensorCapture || !PalletSensorDepthCapture) return;
	// RGB and depth must keep the same visibility set.  Hiding fork geometry in
	// only RGB creates a false image/depth correspondence during diagnostics.
	PalletSensorCapture->ClearHiddenComponents();
	PalletSensorDepthCapture->ClearHiddenComponents();
	if (bSensorOcclusionDiagnosticHideForks)
	{
		for (UPrimitiveComponent* Part : {static_cast<UPrimitiveComponent*>(LeftForkVisual.Get()), static_cast<UPrimitiveComponent*>(RightForkVisual.Get()), static_cast<UPrimitiveComponent*>(ForkCarriageVisual.Get()), static_cast<UPrimitiveComponent*>(ReachVisual.Get())})
		{
			if (!Part) continue;
			PalletSensorCapture->HideComponent(Part);
			PalletSensorDepthCapture->HideComponent(Part);
		}
	}
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_VISION] I paired RGB-D fork/carriage occlusion diagnostic=%d; this does not change vehicle physics."), bSensorOcclusionDiagnosticHideForks);
}
void AAutomatedForklift::ToggleLidarDebug()
{
	if (AAutomatedForklift* Viewed = ViewedSensorInputTarget(this); Viewed != this) { Viewed->ToggleLidarDebug(); return; }
	if (NavigationSensor) NavigationSensor->ToggleDebugVisible();
}

void AAutomatedForklift::ToggleSlamMapDebug()
{
	if (AAutomatedForklift* Viewed = ViewedSensorInputTarget(this); Viewed != this) { Viewed->ToggleSlamMapDebug(); return; }
	if (SlamComponent) SlamComponent->ToggleMap();
}

void AAutomatedForklift::CameraYaw(float V) { if (bCameraOrbiting && !FMath::IsNearlyZero(V)) { CameraYawDeg += V * 2.f; CameraBoom->SetRelativeRotation(FRotator(CameraPitchDeg, CameraYawDeg, 0.f)); } }
void AAutomatedForklift::CameraPitch(float V) { if (bCameraOrbiting && !FMath::IsNearlyZero(V)) { CameraPitchDeg = FMath::Clamp(CameraPitchDeg + V * 2.f, CameraMinPitchDeg, CameraMaxPitchDeg); CameraBoom->SetRelativeRotation(FRotator(CameraPitchDeg, CameraYawDeg, 0.f)); } }
void AAutomatedForklift::CameraZoom(float V) { if (!FMath::IsNearlyZero(V)) { if (AForkliftPlayerController* PC = Cast<AForkliftPlayerController>(GetController()); PC && PC->ZoomSelectionMap(V)) return; CameraDistanceCm = FMath::Clamp(CameraDistanceCm - V * CameraZoomStepCm, CameraMinDistanceCm, CameraMaxDistanceCm); CameraBoom->TargetArmLength = CameraDistanceCm; } }

bool AAutomatedForklift::IsMovementDeeperIntoInitialOverlap(const FHitResult& Hit, const FVector& WorldDelta) const
{
	if (!Hit.bStartPenetrating) return true;
	FVector EscapeNormal = Hit.Normal.GetSafeNormal();
	if (EscapeNormal.IsNearlyZero()) EscapeNormal = Hit.ImpactNormal.GetSafeNormal();
	// Sweep MTD normals point out of the overlap. Moving against that direction
	// deepens it; moving with it is an allowed escape attempt.
	// A tangential move (dot ~= 0) cannot make a penetration deeper.  This is
	// important for a raised load whose deck has a stale floor overlap at the
	// start of a horizontal sweep: W/S must still permit it to escape/slide.
	return EscapeNormal.IsNearlyZero() || FVector::DotProduct(WorldDelta, EscapeNormal) < -KINDA_SMALL_NUMBER;
}

void AAutomatedForklift::RecordCollision(const TCHAR* Operation, UPrimitiveComponent* SourceComponent, const FHitResult& Hit, const FVector& WorldDelta, bool bBlocked)
{
	LastCollisionHit = Hit;
	LastBlockingComponent = SourceComponent;
	LastCollisionHitExpireTime = GetWorld() ? GetWorld()->GetTimeSeconds() + 1.f : 0.f;
	const FString Signature = FString::Printf(TEXT("%s|%s|%s|%s|%d"), Operation, *GetNameSafe(SourceComponent), *GetNameSafe(Hit.GetActor()), *GetNameSafe(Hit.GetComponent()), Hit.bStartPenetrating);
	const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	if (Signature != LastCollisionLogSignature || Now - LastCollisionLogTime >= .75f)
	{
		LastCollisionLogSignature = Signature;
		LastCollisionLogTime = Now;
		UE_LOG(LogTemp, Warning, TEXT("[R16HD_COLLISION_FIX_V2] Forklift collision %s: operation=%s source=%s sourceOwner=%s sourceLocation=%s otherActor=%s otherComponent=%s direction=%s impact=%s normal=%s blocking=%d startPenetrating=%d time=%.3f"),
			bBlocked ? TEXT("BLOCK") : TEXT("ESCAPE/OBSERVE"), Operation, *GetNameSafe(SourceComponent),
			*GetNameSafe(SourceComponent ? SourceComponent->GetOwner() : nullptr), SourceComponent ? *SourceComponent->GetComponentLocation().ToString() : TEXT("(none)"), *GetNameSafe(Hit.GetActor()), *GetNameSafe(Hit.GetComponent()),
			*WorldDelta.GetSafeNormal().ToString(), *Hit.ImpactPoint.ToString(), *Hit.ImpactNormal.ToString(), Hit.bBlockingHit, Hit.bStartPenetrating, Hit.Time);
	}
	const bool bSupportedLoadContact = IsSupportedPallet(Hit.GetActor()) || SourceComponent == ForkBackrestCollision;
	// A sweep that stops the requested motion before its first impact is an
	// obstacle warning, not a measured impact. Keep blocking the move, but do
	// not fabricate an impulse or cancel an otherwise recoverable pickup.
	const bool bActualContact = Hit.bStartPenetrating || Hit.Time <= KINDA_SMALL_NUMBER;
	if (bBlocked && bActualContact && !WorldDelta.IsNearlyZero() && !bSupportedLoadContact)
	{
		const FVector ContactNormal = !Hit.ImpactNormal.IsNearlyZero() ? Hit.ImpactNormal.GetSafeNormal() : Hit.Normal.GetSafeNormal();
		const FVector SweepVelocity = WorldDelta / FMath::Max(.001f, CollisionMeasureDeltaSeconds);
		const float ClosingSpeedCmPerSec = ContactNormal.IsNearlyZero()
			? SweepVelocity.Size()
			: FMath::Max(0.f, -FVector::DotProduct(SweepVelocity, ContactNormal));
		const float EffectiveMassKg = FMath::Max(1.f, ChassisMassKg + LiftAssemblyMassKg + ReachAssemblyMassKg + ForkCarrierAssemblyMassKg + SupportedLoadKg);
		LastEstimatedImpactImpulseNs = EffectiveMassKg * ClosingSpeedCmPerSec / 100.f;
		if (LastEstimatedImpactImpulseNs >= ImpactWarningImpulseNs)
		{
			LastCollisionSeverity = TEXT("Warning");
			const int32 CurrentFrame = static_cast<int32>(GFrameCounter);
			if (CurrentFrame != LastImpactResponseFrameNumber)
			{
				LastImpactResponseFrameNumber = CurrentFrame;
				UE_LOG(LogTemp, Warning, TEXT("[R16HD_IMPACT] severity=WARNING estimatedImpulse=%.0fNs closingSpeed=%.1fcm/s source=%s obstacle=%s"),
					LastEstimatedImpactImpulseNs, ClosingSpeedCmPerSec, *GetNameSafe(SourceComponent), *GetNameSafe(Hit.GetComponent()));
				if (GEngine) GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this) + 40, 3.f, FColor::Orange,
					FString::Printf(TEXT("충돌 경고 — 추정 충격량 %.0f N·s"), LastEstimatedImpactImpulseNs));
			}

			if (LastEstimatedImpactImpulseNs >= ImpactStopImpulseNs)
			{
				LastCollisionSeverity = TEXT("Safety stop");
				CollisionSafetyStopRemainingSeconds = FMath::Max(CollisionSafetyStopRemainingSeconds, ImpactStopDurationSeconds);
				bImpactSafetyStopActive = true;
				DriveInput = SteerInput = AutoDriveInput = AutoSteerInput = 0.f;
				if (IsAutoPickupMotionActive()) CancelAutoPickup(TEXT("충격량 초과 — 충돌 안전 정지"), true);
				if (GEngine) GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this) + 41, 3.f, FColor::Red,
					FString::Printf(TEXT("충돌 안전 정지 — %.0f N·s"), LastEstimatedImpactImpulseNs));
				UE_LOG(LogTemp, Error, TEXT("[R16HD_IMPACT] severity=SAFETY_STOP estimatedImpulse=%.0fNs hold=%.2fs"), LastEstimatedImpactImpulseNs, ImpactStopDurationSeconds);
			}

			if (LastEstimatedImpactImpulseNs >= ImpactLoadEjectImpulseNs && !SupportedLoadActors.IsEmpty() && CurrentFrame != LastLoadEjectFrameNumber)
			{
				LastLoadEjectFrameNumber = CurrentFrame;
				const FVector ImpactDirection = WorldDelta.GetSafeNormal();
				const FVector EjectDirection = (ImpactDirection + FVector::UpVector * .08f).GetSafeNormal();
				for (const TWeakObjectPtr<AActor>& WeakLoad : SupportedLoadActors)
				{
					AActor* LoadActor = WeakLoad.Get();
					UPrimitiveComponent* LoadBody = LoadActor ? Cast<UPrimitiveComponent>(LoadActor->GetRootComponent()) : nullptr;
					if (!LoadBody || !LoadBody->IsSimulatingPhysics()) continue;
					float LoadMassKg = 1.f;
					if (const APallet* Pallet = Cast<APallet>(LoadActor)) LoadMassKg = Pallet->GetConfiguredMassKg();
					else if (const AWoodPallet* WoodPallet = Cast<AWoodPallet>(LoadActor)) LoadMassKg = WoodPallet->GetConfiguredMassKg();
					const FVector LoadImpulseKgCmPerSec = EjectDirection * LoadMassKg * ClosingSpeedCmPerSec * ImpactLoadTransferFraction;
					LoadBody->AddImpulse(LoadImpulseKgCmPerSec, NAME_None, false);
				}
				bImpactLoadEjectTriggered = true;
				LastCollisionSeverity = TEXT("Load ejection");
				UE_LOG(LogTemp, Error, TEXT("[R16HD_IMPACT] severity=LOAD_EJECTION estimatedImpulse=%.0fNs transfer=%.2f supportedLoads=%d"),
					LastEstimatedImpactImpulseNs, ImpactLoadTransferFraction, SupportedLoadActors.Num());
				if (GEngine) GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this) + 42, 4.f, FColor::Red,
					TEXT("강한 충격 — 적재 팔레트에 충격량 전달"));
			}
		}
	}
	CollisionDebugStatus = FString::Printf(TEXT("%s: %s vs %s (%s)%s"), Operation, *GetNameSafe(SourceComponent), *GetNameSafe(Hit.GetComponent()),
		*GetNameSafe(Hit.GetActor()), Hit.bStartPenetrating ? TEXT(" [initial overlap]") : TEXT(""));
}

bool AAutomatedForklift::SweepForkliftPart(UBoxComponent* Component, const FVector& WorldDelta, const TCHAR* Operation, FHitResult& OutHit, const AActor* ExtraIgnoredActor)
{
	if (!Component || WorldDelta.IsNearlyZero()) return false;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(ForkliftPartSweep), false, this);
	// A supported load travels through Chaos contacts with the physical backrest.
	// Do not treat that same load as a stationary world obstacle on every frame.
	for (const TWeakObjectPtr<AActor>& Load : SupportedLoadActors)
		if (Load.IsValid()) Params.AddIgnoredActor(Load.Get());
	if (ExtraIgnoredActor) Params.AddIgnoredActor(ExtraIgnoredActor);
	if (!GetWorld()->SweepSingleByChannel(OutHit, Component->GetComponentLocation(), Component->GetComponentLocation() + WorldDelta,
		Component->GetComponentQuat(), ECC_WorldDynamic, FCollisionShape::MakeBox(Component->GetScaledBoxExtent()), Params) || !OutHit.bBlockingHit) return false;
	const bool bBlocked = !OutHit.bStartPenetrating || IsMovementDeeperIntoInitialOverlap(OutHit, WorldDelta);
	RecordCollision(Operation, Component, OutHit, WorldDelta, bBlocked);
	return bBlocked;
}

bool AAutomatedForklift::SweepForkliftBody(const FVector& WorldDelta, const TCHAR* Operation, FHitResult& OutHit, bool bRecordCollision)
{
	if (!BodyCollision || WorldDelta.IsNearlyZero() || !GetWorld()) return false;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(ForkliftBodySweep), false, this);
	if (CarriedPallet) Params.AddIgnoredActor(CarriedPallet.Get());
	for (const auto& Supported : SupportedLoadActors)
		if (Supported.IsValid()) Params.AddIgnoredActor(Supported.Get());
	if (!GetWorld()->SweepSingleByChannel(OutHit, BodyCollision->GetComponentLocation(), BodyCollision->GetComponentLocation() + WorldDelta,
		BodyCollision->GetComponentQuat(), ECC_Pawn, FCollisionShape::MakeBox(BodyCollision->GetScaledBoxExtent()), Params) || !OutHit.bBlockingHit) return false;
	const bool bBlocked = !OutHit.bStartPenetrating || IsMovementDeeperIntoInitialOverlap(OutHit, WorldDelta);
	if (bRecordCollision) RecordCollision(Operation, BodyCollision, OutHit, WorldDelta, bBlocked);
	return bBlocked;
}

bool AAutomatedForklift::SweepForkPartAgainstFixedObstacle(UBoxComponent* Component, const FVector& WorldDelta, const TCHAR* Operation, FHitResult& OutHit)
{
	if (!Component || WorldDelta.IsNearlyZero()) return false;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(ForkFixedObstacleSweep), false, this);
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_WorldStatic);
	if (!GetWorld()->SweepSingleByObjectType(OutHit, Component->GetComponentLocation(), Component->GetComponentLocation() + WorldDelta,
		Component->GetComponentQuat(), Objects, FCollisionShape::MakeBox(Component->GetScaledBoxExtent()), Params) || !OutHit.bBlockingHit) return false;
	const bool bBlocked = !OutHit.bStartPenetrating || IsMovementDeeperIntoInitialOverlap(OutHit, WorldDelta);
	RecordCollision(Operation, Component, OutHit, WorldDelta, bBlocked);
	return bBlocked;
}

bool AAutomatedForklift::IsForkAxisMotionBlockedByFixedObstacle(const FVector& WorldDelta, const TCHAR* Operation)
{
	for (UBoxComponent* Tine : {LeftForkCollision.Get(), RightForkCollision.Get()})
	{
		FHitResult Hit;
		if (SweepForkPartAgainstFixedObstacle(Tine, WorldDelta, Operation, Hit)) return true;
	}
	return false;
}

bool AAutomatedForklift::IsSupportedPallet(const AActor* Actor) const
{
	if (!Actor) return false;
	if (Actor == CarriedPallet.Get()) return true;
	return SupportedLoadActors.ContainsByPredicate([Actor](const TWeakObjectPtr<AActor>& Pallet) { return Pallet.Get() == Actor; });
}

void AAutomatedForklift::GetSupportedPalletShapes(TArray<UBoxComponent*>& OutShapes) const
{
	const auto AddShapes = [&OutShapes](const AActor* Pallet)
	{
		if (!Pallet) return;
		TInlineComponentArray<UBoxComponent*> Shapes;
		Pallet->GetComponents(Shapes);
		for (UBoxComponent* Shape : Shapes)
			if (Shape->IsQueryCollisionEnabled()) OutShapes.AddUnique(Shape);
	};
	AddShapes(CarriedPallet.Get());
	for (const auto& Pallet : SupportedLoadActors) AddShapes(Pallet.Get());
}

bool AAutomatedForklift::WouldForkRotationHitFixedObstacle(float DeltaYawDegrees) const
{
	if (FMath::IsNearlyZero(DeltaYawDegrees) || !GetWorld()) return false;
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_WorldStatic);
	FCollisionQueryParams Params(SCENE_QUERY_STAT(ForkFixedRotationOverlap), false, this);
	const FVector Pivot = GetActorLocation();
	// A single end-pose overlap can miss a long fork sweeping through a rack at
	// a low frame rate.  Test short yaw increments, not just the final pose.
	const int32 StepCount = FMath::Max(1, FMath::CeilToInt(FMath::Abs(DeltaYawDegrees) / 2.5f));
	// Check the actual outer envelope for a steering step.  The support legs
	// are deliberately included: the root box alone does not cover their full
	// lateral sweep, and the fork tines can be raised or extended beyond it.
	TArray<UBoxComponent*> RotationParts = {LeftForkCollision.Get(), RightForkCollision.Get(),
		LeftSupportLegCollision.Get(), RightSupportLegCollision.Get(), LeftMastRailCollision.Get(),
		RightMastRailCollision.Get(), MastTopCrossbarCollision.Get()};
	GetSupportedPalletShapes(RotationParts);
	for (UBoxComponent* Tine : RotationParts)
	{
		if (!Tine) continue;
		const bool bCurrentOverlap = GetWorld()->OverlapAnyTestByObjectType(Tine->GetComponentLocation(), Tine->GetComponentQuat(), Objects, FCollisionShape::MakeBox(Tine->GetScaledBoxExtent()), Params);
		for (int32 StepIndex = 1; StepIndex <= StepCount; ++StepIndex)
		{
			const float StepYaw = DeltaYawDegrees * static_cast<float>(StepIndex) / static_cast<float>(StepCount);
			const FQuat RotationDelta(FVector::UpVector, FMath::DegreesToRadians(StepYaw));
			const FVector CandidateLocation = Pivot + RotationDelta.RotateVector(Tine->GetComponentLocation() - Pivot);
			const FQuat CandidateRotation = RotationDelta * Tine->GetComponentQuat();
			const bool bCandidateOverlap = GetWorld()->OverlapAnyTestByObjectType(CandidateLocation, CandidateRotation, Objects, FCollisionShape::MakeBox(Tine->GetScaledBoxExtent()), Params);
			if (bCandidateOverlap && !bCurrentOverlap)
			{
				UE_LOG(LogTemp, Warning, TEXT("[R16HD_KINEMATIC_FORK_V7] steering limited by fixed obstacle: part=%s yawDelta=%.2f step=%d/%d"), *GetNameSafe(Tine), DeltaYawDegrees, StepIndex, StepCount);
				return true;
			}
		}
	}
	return false;
}

bool AAutomatedForklift::SweepCarriedPallet(const FVector& WorldDelta, const TCHAR* Operation, FHitResult& OutHit)
{
	if (CarriedPallet && !SupportedLoadActors.Contains(CarriedPallet) && SweepLoadAgainstExternal(CarriedPallet, CarriedPallet->GetCollisionShapes(), WorldDelta, Operation, OutHit)) return true;
	for (const TWeakObjectPtr<AActor>& Load : SupportedLoadActors)
	{
		AActor* Actor = Load.Get();
		if (APallet* Pallet = Cast<APallet>(Actor))
		{
			if (SweepLoadAgainstExternal(Pallet, Pallet->GetCollisionShapes(), WorldDelta, Operation, OutHit)) return true;
		}
		else if (AWoodPallet* WoodPallet = Cast<AWoodPallet>(Actor))
		{
			if (SweepLoadAgainstExternal(WoodPallet, WoodPallet->GetCollisionShapes(), WorldDelta, Operation, OutHit)) return true;
		}
	}
	return false;
}

bool AAutomatedForklift::SweepLoadAgainstExternal(AActor* LoadActor, const TArray<TObjectPtr<UBoxComponent>>& LoadShapes, const FVector& WorldDelta, const TCHAR* Operation, FHitResult& OutHit)
{
	if (!LoadActor || WorldDelta.IsNearlyZero()) return false;
	FCollisionQueryParams Params(SCENE_QUERY_STAT(ForkliftCarriedPalletSweep), false, this);
	// Actor ignores cover the normal case.  Add every participating component as
	// well, so another collision component on this forklift or this same pallet
	// can never be reported as an external carried-load obstacle.
	Params.AddIgnoredActor(LoadActor);
	TArray<UPrimitiveComponent*> ForkliftPrimitives;
	GetComponents<UPrimitiveComponent>(ForkliftPrimitives);
	for (UPrimitiveComponent* Primitive : ForkliftPrimitives) Params.AddIgnoredComponent(Primitive);
	for (UBoxComponent* LoadShape : LoadShapes) if (LoadShape) Params.AddIgnoredComponent(LoadShape);
	FCollisionObjectQueryParams ObjectParams(FCollisionObjectQueryParams::AllObjects);
	for (UBoxComponent* Shape : LoadShapes)
	{
		if (!Shape) continue;
		FHitResult ShapeHit;
		if (GetWorld()->SweepSingleByObjectType(ShapeHit, Shape->GetComponentLocation(), Shape->GetComponentLocation() + WorldDelta,
			Shape->GetComponentQuat(), ObjectParams, FCollisionShape::MakeBox(Shape->GetScaledBoxExtent()), Params) && ShapeHit.bBlockingHit)
		{
			const bool bBlocked = !ShapeHit.bStartPenetrating || IsMovementDeeperIntoInitialOverlap(ShapeHit, WorldDelta);
			RecordCollision(Operation, Shape, ShapeHit, WorldDelta, bBlocked);
			if (bBlocked) { OutHit = ShapeHit; return true; }
		}
	}
	return false;
}

void AAutomatedForklift::DrawCollisionDebug()
{
	if (!bCollisionDebugVisible || !GetWorld()) return;
	const float Now = GetWorld()->GetTimeSeconds();
	if (bEnableCollisionDebugHeartbeatLog && Now - LastCollisionDebugHeartbeatTime >= 1.f)
	{
		LastCollisionDebugHeartbeatTime = Now;
		UE_LOG(LogTemp, Warning, TEXT("[R16HD_COLLISION_DEBUG_HEARTBEAT] forklift=%s body=%s leftFork=%s rightFork=%s legs=(%s,%s) carried=%s support=%s"),
			*GetName(), *BodyCollision->GetComponentLocation().ToString(), *LeftForkCollision->GetComponentLocation().ToString(), *RightForkCollision->GetComponentLocation().ToString(),
			*LeftSupportLegCollision->GetComponentLocation().ToString(), *RightSupportLegCollision->GetComponentLocation().ToString(), *GetNameSafe(CarriedPallet), *PalletSupportDebugStatus);
	}
	const auto DrawBox = [this](UBoxComponent* Component)
	{
		if (!Component) return;
		const bool bHighlighted = Component == LastBlockingComponent.Get() && GetWorld()->GetTimeSeconds() <= LastCollisionHitExpireTime;
		DrawDebugBox(GetWorld(), Component->GetComponentLocation(), Component->GetScaledBoxExtent(), Component->GetComponentQuat(), bHighlighted ? FColor::Yellow : FColor::Red, false, 0.f, 0, 1.5f);
	};
	DrawBox(ForkBackrestCollision); DrawBox(BodyCollision); DrawBox(LiftPhysicsBody); DrawBox(ReachPhysicsBody); DrawBox(ForkPhysicsBody); DrawBox(LeftForkCollision); DrawBox(RightForkCollision); DrawBox(LeftSupportLegCollision); DrawBox(RightSupportLegCollision); DrawBox(LeftMastRailCollision); DrawBox(RightMastRailCollision); DrawBox(MastTopCrossbarCollision);
	for (TActorIterator<APallet> It(GetWorld()); It; ++It)
	{
		for (UBoxComponent* Shape : It->GetCollisionShapes()) DrawBox(Shape);
		FHitResult PhysicsHit;
		UPrimitiveComponent* PhysicsOther = nullptr;
		if (It->GetRecentPhysicsContact(1.f, PhysicsHit, PhysicsOther))
		{
			const FVector Point = PhysicsHit.ImpactPoint;
			DrawDebugSphere(GetWorld(), Point, 8.f, 10, FColor::Cyan, false, 0.f, 0, 1.25f);
			DrawDebugDirectionalArrow(GetWorld(), Point, Point + PhysicsHit.ImpactNormal.GetSafeNormal() * 35.f, 10.f, FColor::Cyan, false, 0.f, 0, 1.25f);
		}
	}
	for (TActorIterator<AWoodPallet> It(GetWorld()); It; ++It)
	{
		for (UBoxComponent* Shape : It->GetCollisionShapes()) DrawBox(Shape);
		UPrimitiveComponent* PhysicsOther = nullptr;
		if (It->GetRecentForkContact(1.f, PhysicsOther) && PhysicsOther)
		{
			DrawDebugSphere(GetWorld(), PhysicsOther->GetComponentLocation(), 7.f, 10, FColor::Orange, false, 0.f, 0, 1.25f);
		}
	}
	if (GetWorld()->GetTimeSeconds() <= LastCollisionHitExpireTime && LastCollisionHit.bBlockingHit)
	{
		const FVector Point = LastCollisionHit.ImpactPoint;
		const FVector Normal = LastCollisionHit.ImpactNormal.GetSafeNormal();
		DrawDebugSphere(GetWorld(), Point, 10.f, 10, FColor::Yellow, false, 0.f, 0, 1.5f);
		DrawDebugDirectionalArrow(GetWorld(), Point, Point + Normal * 45.f, 12.f, FColor::Yellow, false, 0.f, 0, 1.5f);
	}
	if (GEngine) GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this) + 1, .1f, FColor::Yellow,
		FString::Printf(TEXT("%s | %s"), CollisionDebugStatus.IsEmpty() ? TEXT("Collision: no blocking hit") : *CollisionDebugStatus,
			PalletSupportDebugStatus.IsEmpty() ? TEXT("Pallet: not supported") : *PalletSupportDebugStatus));
	if (GEngine) GEngine->AddOnScreenDebugMessage(reinterpret_cast<uint64>(this) + 2, .1f, FColor::Cyan,
		ActuatorDebugStatus.IsEmpty() ? TEXT("Chaos actuators: awaiting input") : ActuatorDebugStatus);
}

void AAutomatedForklift::DrawPalletSensorDebug() const
{
	if (!bCollisionDebugVisible || !GetWorld() || !PalletSensorCapture) return;
	const FVector Location = PalletSensorCapture->GetComponentLocation();
	const FVector Forward = PalletSensorCapture->GetForwardVector();
	const float HalfAngleRad = FMath::DegreesToRadians(PalletSensorFieldOfViewDeg * .5f);
	DrawDebugSphere(GetWorld(), Location, 7.f, 10, FColor::Cyan, false, 0.f, 0, 1.5f);
	DrawDebugDirectionalArrow(GetWorld(), Location, Location + Forward * 90.f, 16.f, FColor::Cyan, false, 0.f, 0, 2.f);
	DrawDebugCone(GetWorld(), Location, Forward, 180.f, HalfAngleRad, HalfAngleRad, 12, FColor::Cyan, false, 0.f, 0, 1.f);
}

void AAutomatedForklift::SpawnPallet()
{
	if (!GetWorld()) return;
	const FVector SpawnLocation = GetActorLocation() + GetActorForwardVector() * 300.f;
	FActorSpawnParameters Params;
	Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	GetWorld()->SpawnActor<APallet>(APallet::StaticClass(), FVector(SpawnLocation.X, SpawnLocation.Y, 1.f), GetActorRotation(), Params);
}

void AAutomatedForklift::InteractWithPallet()
{
	// Transport is intentionally contact-only.  Keeping this input as a visible
	// diagnostic prevents an old debug attachment path from silently replacing
	// the Chaos pallet response during camera/automation development.
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_KINEMATIC_FORK_V7] G attachment is disabled: lift the dynamic pallet by physical fork contact."));
	PalletSupportDebugStatus = TEXT("Pallet: physical fork contact (G attachment disabled)");
}

void AAutomatedForklift::UpdateSupportedLoadState()
{
	SupportedLoadKg = 0.f;
	SupportedLoadActors.Reset();
	ActiveLoadFriction = 0.f;
	ActiveLoadCollisionStatus = TEXT("No supported load");
	bOverRatedCapacity = false;
	if (!GetWorld() || !LeftForkCollision || !RightForkCollision) { CurrentDriveSpeedMultiplier = 1.f; return; }

	const FTransform ForkFrame = ForkCarriage->GetComponentTransform();
	const auto LocalBounds = [&ForkFrame](const UBoxComponent* Shape)
	{
		return Shape->CalcBounds(Shape->GetComponentTransform().GetRelativeTransform(ForkFrame)).GetBox();
	};
	const FBox LeftBounds = LocalBounds(LeftForkCollision);
	const FBox RightBounds = LocalBounds(RightForkCollision);
	const double FloorZ = GetActorLocation().Z - BodyCollision->GetScaledBoxExtent().Z;
	const auto IsPalletOffFloor = [FloorZ](const AActor* Pallet)
	{
		if (!Pallet) return false;
		TInlineComponentArray<UBoxComponent*> Shapes;
		Pallet->GetComponents(Shapes);
		double Bottom = TNumericLimits<double>::Max();
		for (const UBoxComponent* Shape : Shapes)
			if (Shape->IsQueryCollisionEnabled()) Bottom = FMath::Min(Bottom, Shape->Bounds.GetBox().Min.Z);
		return Bottom > FloorZ + 2.0;
	};
	const auto IsRestingOnBothForks = [&](const AActor* Pallet)
	{
		if (LiftCm < 2.f) return false;
		TInlineComponentArray<UBoxComponent*> Shapes;
		Pallet->GetComponents(Shapes);
		double PalletBottom = TNumericLimits<double>::Max();
		bool bLeft = false, bRight = false;
		const auto SupportsFork = [this](const FBox& Surface, const FBox& Fork)
		{
			const double Depth = FMath::Min(Surface.Max.X, Fork.Max.X) - FMath::Max(Surface.Min.X, Fork.Min.X);
			const double Width = FMath::Min(Surface.Max.Y, Fork.Max.Y) - FMath::Max(Surface.Min.Y, Fork.Min.Y);
			const double Gap = Surface.Min.Z - Fork.Max.Z;
			return Depth >= 8.0 && Width >= 2.0 && Gap >= -2.0 && Gap <= PalletSupportContactToleranceCm;
		};
		for (const UBoxComponent* Shape : Shapes)
		{
			if (!Shape->IsQueryCollisionEnabled()) continue;
			PalletBottom = FMath::Min(PalletBottom, Shape->Bounds.GetBox().Min.Z);
			const FBox Surface = LocalBounds(Shape);
			bLeft |= SupportsFork(Surface, LeftBounds);
			bRight |= SupportsFork(Surface, RightBounds);
		}
		return bLeft && bRight && PalletBottom > FloorZ + 2.0;
	};

	// APallet has exact opening/insertion validation.  This keeps a nearby pallet
	// from being counted until both physical tines actually support it.
	for (TActorIterator<APallet> It(GetWorld()); It; ++It)
	{
		APallet* Pallet = *It;
		FString Reason;
		const float ForkTopZ = FMath::Min(
			LeftForkCollision->GetComponentLocation().Z + LeftForkCollision->GetScaledBoxExtent().Z,
			RightForkCollision->GetComponentLocation().Z + RightForkCollision->GetScaledBoxExtent().Z);
		const float SupportSurfaceZ = Pallet ? Pallet->GetForkSupportSurfaceWorldZ() : 0.f;
		if (Pallet && LiftCm >= 2.f && IsPalletOffFloor(Pallet) && ((Pallet->CanSupportFromForks(LeftForkCollision, RightForkCollision, MinimumPalletSupportInsertionCm, Reason)
			&& ForkTopZ >= SupportSurfaceZ - PalletSupportContactToleranceCm
			&& ForkTopZ <= SupportSurfaceZ + PalletSupportContactToleranceCm + 5.f) || IsRestingOnBothForks(Pallet)))
		{
			SupportedLoadKg += Pallet->GetConfiguredMassKg();
			SupportedLoadActors.AddUnique(Pallet);
			ActiveLoadFriction = FMath::Max(ActiveLoadFriction, Pallet->GetSurfaceFriction());
			ActiveLoadCollisionStatus = TEXT("Forks supporting pallet");
		}
	}

	// Spawned wood pallets have separated collision rails.  Their support is
	// measured in the fork-carriage frame, after a recent physical fork contact.
	for (TActorIterator<AWoodPallet> It(GetWorld()); It; ++It)
	{
		AWoodPallet* Pallet = *It;
		if (Pallet && !Pallet->IsPlacementPreview() && LiftCm >= 2.f && IsPalletOffFloor(Pallet) && (Pallet->CanSupportFromForks(LeftForkCollision, RightForkCollision, MinimumPalletSupportInsertionCm, PalletSupportContactToleranceCm) || IsRestingOnBothForks(Pallet)))
		{
			SupportedLoadKg += Pallet->GetConfiguredMassKg();
			SupportedLoadActors.AddUnique(Pallet);
			ActiveLoadFriction = FMath::Max(ActiveLoadFriction, Pallet->GetSurfaceFriction());
			ActiveLoadCollisionStatus = TEXT("Forks supporting wood pallet");
		}
	}

	bIsLoaded = SupportedLoadKg > KINDA_SMALL_NUMBER;
	const float RatedCapacityKg = FMath::Max(1.f, Dimensions.RatedLoadKg);
	const float LoadRatio = FMath::Clamp(SupportedLoadKg / RatedCapacityKg, 0.f, 1.f);
	bOverRatedCapacity = SupportedLoadKg > RatedCapacityKg + KINDA_SMALL_NUMBER;
	CurrentDriveSpeedMultiplier = FMath::Lerp(1.f, RatedLoadSpeedMultiplier, LoadRatio);
	if (bOverRatedCapacity)
	{
		CurrentDriveSpeedMultiplier = FMath::Min(CurrentDriveSpeedMultiplier, OverCapacityTravelSpeedMultiplier);
		ActiveLoadCollisionStatus = FString::Printf(TEXT("OVER CAPACITY: %.0f / %.0f kg — lift/extend blocked"), SupportedLoadKg, RatedCapacityKg);
		return;
	}

	if (bIsLoaded)
	{
		const float MaximumTravelHeightCm = FMath::Max(LoadedSafeTravelForkHeightCm + 1.f, MaximumForkTopHeightAboveGroundCm);
		const float HeightRatio = FMath::Clamp(
			(GetForkTopHeightAboveGroundCm() - LoadedSafeTravelForkHeightCm) /
			(MaximumTravelHeightCm - LoadedSafeTravelForkHeightCm), 0.f, 1.f);
		const float ReachRatio = FMath::Clamp(ReachCm / FMath::Max(1.f, Dimensions.ReachTravelCm), 0.f, 1.f);
		const float HeightSpeedMultiplier = FMath::Lerp(1.f, LoadedTravelSpeedAtMaxLiftMultiplier, HeightRatio);
		const float ReachSpeedMultiplier = FMath::Lerp(1.f, LoadedTravelSpeedAtFullReachMultiplier, ReachRatio);
		CurrentDriveSpeedMultiplier = FMath::Min(CurrentDriveSpeedMultiplier, FMath::Min(HeightSpeedMultiplier, ReachSpeedMultiplier));
	}
}

void AAutomatedForklift::ApplySupportedLoadInertialForces(const FVector& ChassisLinearAccelerationWorld, float YawRateRadPerSec, float YawAccelerationRadPerSec2)
{
	SupportedLoadAccelerationCmPerSec2 = 0.f;
	bSupportedLoadSlipRisk = false;
	if (SupportedLoadActors.IsEmpty() || !BodyCollision || !GetWorld()) return;

	const FVector YawAxis = GetActorUpVector();
	const FVector YawVelocity = YawAxis * YawRateRadPerSec;
	const FVector YawAcceleration = YawAxis * YawAccelerationRadPerSec2;
	for (const TWeakObjectPtr<AActor>& WeakLoad : SupportedLoadActors)
	{
		AActor* LoadActor = WeakLoad.Get();
		UPrimitiveComponent* LoadBody = LoadActor ? Cast<UPrimitiveComponent>(LoadActor->GetRootComponent()) : nullptr;
		if (!LoadBody || !LoadBody->IsSimulatingPhysics()) continue;

		const FVector OffsetFromTruckPivot = LoadBody->GetCenterOfMass() - GetActorLocation();
		const FVector TangentialAcceleration = FVector::CrossProduct(YawAcceleration, OffsetFromTruckPivot);
		const FVector CentripetalAcceleration = FVector::CrossProduct(YawVelocity, FVector::CrossProduct(YawVelocity, OffsetFromTruckPivot));
		const FVector TotalTruckAcceleration = ChassisLinearAccelerationWorld + TangentialAcceleration + CentripetalAcceleration;
		const float RequiredFrictionAcceleration = TotalTruckAcceleration.Size();
		SupportedLoadAccelerationCmPerSec2 = FMath::Max(SupportedLoadAccelerationCmPerSec2, RequiredFrictionAcceleration);

		float PalletSurfaceFriction = 1.f;
		if (const APallet* Pallet = Cast<APallet>(LoadActor)) PalletSurfaceFriction = Pallet->GetSurfaceFriction();
		else if (const AWoodPallet* WoodPallet = Cast<AWoodPallet>(LoadActor)) PalletSurfaceFriction = WoodPallet->GetSurfaceFriction();
		const float ContactFriction = FMath::Max(0.f, ForkLoadFrictionCoefficient) * FMath::Max(0.f, PalletSurfaceFriction);
		const float MaximumStaticFrictionAcceleration = ContactFriction * 980.f;
		if (RequiredFrictionAcceleration > MaximumStaticFrictionAcceleration + 1.f) bSupportedLoadSlipRisk = true;

		// Pallets are simulated in world space. Chaos contact friction supplies acceleration;
		// applying a truck-frame inertial force here would double the relative slip.
	}

	if (bSupportedLoadSlipRisk && GetWorld()->GetTimeSeconds() - LastSupportedLoadSlipLogTime >= .5f)
	{
		LastSupportedLoadSlipLogTime = GetWorld()->GetTimeSeconds();
		UE_LOG(LogTemp, Warning, TEXT("[R16HD_LOAD_SLIP] supported load friction limit exceeded: acceleration=%.1fcm/s2, truck-fork friction=%.2f"), SupportedLoadAccelerationCmPerSec2, ForkLoadFrictionCoefficient);
	}
}

float AAutomatedForklift::ComputeStabilitySpeedMultiplier(float LongitudinalAccelerationCmPerSec2, float LateralAccelerationCmPerSec2)
{
	bStabilityLimitActive = false;
	CurrentStabilityMarginCm = 0.f;
	const float LateralGripLimitCmPerSec2 = FMath::Max(1.f, GroundFrictionCoefficient * 980.f);
	const float LateralGripMultiplier = FMath::Abs(LateralAccelerationCmPerSec2) > LateralGripLimitCmPerSec2
		? FMath::Clamp(LateralGripLimitCmPerSec2 / FMath::Abs(LateralAccelerationCmPerSec2), .15f, 1.f)
		: 1.f;
	if (!BodyCollision || !GetWorld()) return LateralGripMultiplier;

	FVector WeightedCenter = FVector::ZeroVector;
	float TotalMassKg = 0.f;
	auto AddMassAtWorldLocation = [this, &WeightedCenter, &TotalMassKg](float MassKg, const FVector& WorldLocation)
	{
		if (MassKg <= KINDA_SMALL_NUMBER) return;
		const FVector LocalLocation = GetActorTransform().InverseTransformPosition(WorldLocation);
		WeightedCenter += LocalLocation * MassKg;
		TotalMassKg += MassKg;
	};
	AddMassAtWorldLocation(ChassisMassKg, BodyCollision->GetComponentLocation());
	if (LiftCarriage) AddMassAtWorldLocation(LiftAssemblyMassKg, LiftCarriage->GetComponentLocation());
	if (ReachCarriage) AddMassAtWorldLocation(ReachAssemblyMassKg, ReachCarriage->GetComponentLocation());
	if (ForkCarriage) AddMassAtWorldLocation(ForkCarrierAssemblyMassKg, ForkCarriage->GetComponentLocation());
	for (const TWeakObjectPtr<AActor>& LoadActor : SupportedLoadActors)
	{
		AActor* Actor = LoadActor.Get();
		if (const APallet* CargoPallet = Cast<APallet>(Actor)) AddMassAtWorldLocation(CargoPallet->GetConfiguredMassKg(), CargoPallet->GetActorLocation());
		else if (const AWoodPallet* WoodPallet = Cast<AWoodPallet>(Actor)) AddMassAtWorldLocation(WoodPallet->GetConfiguredMassKg(), WoodPallet->GetActorLocation());
	}
	if (TotalMassKg <= KINDA_SMALL_NUMBER) return 1.f;

	const FVector Center = WeightedCenter / TotalMassKg;
	RolloverCenterOfMassLocal = Center;
	RolloverInitiatingAccelerationWorld = GetActorForwardVector() * LongitudinalAccelerationCmPerSec2
		+ GetActorRightVector() * LateralAccelerationCmPerSec2;
	const float CenterHeightAboveGroundCm = FMath::Max(1.f, Center.Z + Dimensions.BodyHeightCm * .5f + 2.f);
	const FVector2D EffectiveCenter(
		Center.X - LongitudinalAccelerationCmPerSec2 * CenterHeightAboveGroundCm / 980.f,
		Center.Y - LateralAccelerationCmPerSec2 * CenterHeightAboveGroundCm / 980.f);

	// The reach truck's drive wheel and two load wheels form a triangular support polygon.
	const FVector2D RearWheel(Dimensions.DriveWheelXcm, 0.f);
	const FVector2D FrontLeftWheel(Dimensions.DriveWheelXcm + Dimensions.WheelbaseCm, -Dimensions.LoadWheelLateralOffsetCm);
	const FVector2D FrontRightWheel(Dimensions.DriveWheelXcm + Dimensions.WheelbaseCm, Dimensions.LoadWheelLateralOffsetCm);
	auto SignedEdgeDistance = [&EffectiveCenter](const FVector2D& Start, const FVector2D& End)
	{
		const FVector2D Edge = End - Start;
		const FVector2D ToPoint = EffectiveCenter - Start;
		const float EdgeLength = FMath::Max(1.f, Edge.Size());
		return (Edge.X * ToPoint.Y - Edge.Y * ToPoint.X) / EdgeLength;
	};
	CurrentStabilityMarginCm = FMath::Min(
		FMath::Min(SignedEdgeDistance(RearWheel, FrontLeftWheel), SignedEdgeDistance(FrontLeftWheel, FrontRightWheel)),
		SignedEdgeDistance(FrontRightWheel, RearWheel));
	const float MarginMultiplier = FMath::Clamp(CurrentStabilityMarginCm / FMath::Max(1.f, StabilitySpeedReductionMarginCm), .15f, 1.f);
	bStabilityLimitActive = CurrentStabilityMarginCm < StabilitySpeedReductionMarginCm || LateralGripMultiplier < .999f;
	if (!bStabilityLimitActive) return LateralGripMultiplier;

	if (bIsLoaded && !bOverRatedCapacity)
	{
		ActiveLoadCollisionStatus = CurrentStabilityMarginCm <= 0.f
			? FString::Printf(TEXT("UNSTABLE LOAD: %.1f cm outside support polygon"), -CurrentStabilityMarginCm)
			: FString::Printf(TEXT("STABILITY LIMIT: %.1f cm margin"), CurrentStabilityMarginCm);
	}
	return FMath::Min(MarginMultiplier, LateralGripMultiplier);
}

bool AAutomatedForklift::BeginChassisRolloverIfNeeded()
{
	if (!bEnableChassisRollover || bChassisRolloverActive || bChassisTippedOver
		|| !BodyCollision || CurrentStabilityMarginCm > 0.f)
	{
		return false;
	}

	const FVector2D SupportPoints[] = {
		FVector2D(Dimensions.DriveWheelXcm, 0.f),
		FVector2D(Dimensions.DriveWheelXcm + Dimensions.WheelbaseCm, -Dimensions.LoadWheelLateralOffsetCm),
		FVector2D(Dimensions.DriveWheelXcm + Dimensions.WheelbaseCm, Dimensions.LoadWheelLateralOffsetCm)
	};
	float MinimumSignedDistance = TNumericLimits<float>::Max();
	int32 NearestEdge = INDEX_NONE;
	FVector2D NearestPoint = FVector2D::ZeroVector;
	for (int32 EdgeIndex = 0; EdgeIndex < UE_ARRAY_COUNT(SupportPoints); ++EdgeIndex)
	{
		const FVector2D Start = SupportPoints[EdgeIndex];
		const FVector2D End = SupportPoints[(EdgeIndex + 1) % UE_ARRAY_COUNT(SupportPoints)];
		const FVector2D Edge = End - Start;
		const float EdgeLength = FMath::Max(1.f, Edge.Size());
		const FVector2D ToCom(RolloverCenterOfMassLocal.X - Start.X, RolloverCenterOfMassLocal.Y - Start.Y);
		const float SignedDistance = (Edge.X * ToCom.Y - Edge.Y * ToCom.X) / EdgeLength;
		if (SignedDistance < MinimumSignedDistance)
		{
			MinimumSignedDistance = SignedDistance;
			NearestEdge = EdgeIndex;
			const float AlongEdge = FMath::Clamp(FVector2D::DotProduct(ToCom, Edge) / FVector2D::DotProduct(Edge, Edge), 0.f, 1.f);
			NearestPoint = Start + Edge * AlongEdge;
		}
	}
	if (NearestEdge == INDEX_NONE) return false;

	const FVector2D EdgeStart = SupportPoints[NearestEdge];
	const FVector2D EdgeEnd = SupportPoints[(NearestEdge + 1) % UE_ARRAY_COUNT(SupportPoints)];
	const FVector LocalAxis(EdgeEnd.X - EdgeStart.X, EdgeEnd.Y - EdgeStart.Y, 0.f);
	RolloverAxisWorld = GetActorTransform().TransformVectorNoScale(LocalAxis.GetSafeNormal()).GetSafeNormal();
	RolloverPivotWorld = GetActorTransform().TransformPosition(FVector(NearestPoint.X, NearestPoint.Y, GroundReferenceLocalZcm));
	RolloverStartLocation = GetActorLocation();
	RolloverStartRotation = GetActorQuat();
	RolloverAngularVelocityRadPerSec = 0.f;
	RolloverInertialAccelerationWorld = RolloverInitiatingAccelerationWorld;
	RolloverVerticalOffsetCm = 0.f;
	RolloverSupportEdgeIndex = NearestEdge;
	RolloverTotalMassKg = ChassisMassKg + LiftAssemblyMassKg + ReachAssemblyMassKg + ForkCarrierAssemblyMassKg + SupportedLoadKg;
	bChassisRolloverActive = true;
	ChassisRolloverAngleDeg = 0.f;
	CurrentForwardSpeedCmPerSec = 0.f;
	CurrentYawRateDegPerSec = 0.f;
	TargetForwardSpeedCmPerSec = 0.f;
	UE_LOG(LogTemp, Error, TEXT("[R16HD_ROLLOVER] chassis tip started: margin=%.1fcm edge=%d axis=%s pivot=%s mass=%.0fkg"),
		CurrentStabilityMarginCm, NearestEdge, *RolloverAxisWorld.ToString(), *RolloverPivotWorld.ToString(), RolloverTotalMassKg);
	return true;
}

void AAutomatedForklift::UpdateChassisRollover(float DeltaSeconds)
{
	if (!bChassisRolloverActive || !BodyCollision || !GetWorld() || DeltaSeconds <= SMALL_NUMBER) return;
	const float MassKg = FMath::Max(1.f, RolloverTotalMassKg);
	const FTransform CurrentTransform(GetActorQuat(), GetActorLocation());
	const FVector CenterWorld = CurrentTransform.TransformPosition(RolloverCenterOfMassLocal);
	const FVector EffectiveAcceleration = FVector(0.f, 0.f, -980.f) - RolloverInertialAccelerationWorld;
	const FVector EffectiveForceKgCmPerSec2 = EffectiveAcceleration * MassKg;
	const float TorqueAroundSupportEdge = FVector::DotProduct(FVector::CrossProduct(CenterWorld - RolloverPivotWorld, EffectiveForceKgCmPerSec2), RolloverAxisWorld);
	const float ApproximateInertiaKgCm2 = MassKg * FMath::Max(100.f,
		FVector::DistSquared(CenterWorld, RolloverPivotWorld)
		+ (FMath::Square(Dimensions.OverallLengthCm) + FMath::Square(Dimensions.MaximumWidthCm) + FMath::Square(Dimensions.BodyHeightCm)) / 12.f);
	const float AngularAcceleration = FMath::Clamp(TorqueAroundSupportEdge / ApproximateInertiaKgCm2
		- RolloverAngularDamping * RolloverAngularVelocityRadPerSec, -40.f, 40.f);
	RolloverInertialAccelerationWorld = FMath::VInterpTo(RolloverInertialAccelerationWorld, FVector::ZeroVector, DeltaSeconds, 1.5f);
	RolloverAngularVelocityRadPerSec = FMath::Clamp(RolloverAngularVelocityRadPerSec + AngularAcceleration * DeltaSeconds, -4.f, 4.f);
	const float PreviousAngleRad = FMath::DegreesToRadians(ChassisRolloverAngleDeg);
	const float MaximumAngleRad = FMath::DegreesToRadians(FMath::Clamp(MaximumRolloverAngleDeg, 5.f, 89.f));
	const float NextAngleRad = FMath::Clamp(PreviousAngleRad + RolloverAngularVelocityRadPerSec * DeltaSeconds, -MaximumAngleRad, MaximumAngleRad);
	if (FMath::IsNearlyEqual(NextAngleRad, PreviousAngleRad, KINDA_SMALL_NUMBER))
	{
		RolloverAngularVelocityRadPerSec = 0.f;
		bChassisRolloverActive = false;
		bChassisTippedOver = true;
		return;
	}
	ChassisRolloverAngleDeg = FMath::RadiansToDegrees(NextAngleRad);
	const FQuat RotationAroundEdge(RolloverAxisWorld, NextAngleRad);
	const FQuat CandidateRotation = RotationAroundEdge * RolloverStartRotation;
	FVector CandidateLocation = RolloverPivotWorld + RotationAroundEdge.RotateVector(RolloverStartLocation - RolloverPivotWorld);
	CandidateLocation.Z += RolloverVerticalOffsetCm;

	// Keep the rotating chassis envelope above the local floor while it falls.
	// The static sweep queries are only active during rollover, not during normal driving.
	const FVector Extent = BodyCollision->GetScaledBoxExtent();
	float RequiredFloorShiftCm = 0.f;
	for (int32 Corner = 0; Corner < 8; ++Corner)
	{
		const FVector LocalCorner((Corner & 1) ? Extent.X : -Extent.X, (Corner & 2) ? Extent.Y : -Extent.Y, (Corner & 4) ? Extent.Z : -Extent.Z);
		const FVector WorldCorner = CandidateLocation + CandidateRotation.RotateVector(LocalCorner);
		FHitResult FloorHit;
		FCollisionQueryParams QueryParams(SCENE_QUERY_STAT(ForkliftRolloverGround), false, this);
		if (GetWorld()->LineTraceSingleByChannel(FloorHit, WorldCorner + FVector(0.f, 0.f, 100.f), WorldCorner - FVector(0.f, 0.f, 500.f), ECC_WorldStatic, QueryParams))
		{
			RequiredFloorShiftCm = FMath::Max(RequiredFloorShiftCm, FloorHit.ImpactPoint.Z + 1.f - WorldCorner.Z);
		}
	}
	if (RequiredFloorShiftCm > 0.f)
	{
		RolloverVerticalOffsetCm += RequiredFloorShiftCm;
		CandidateLocation.Z += RequiredFloorShiftCm;
	}
	SetActorLocationAndRotation(CandidateLocation, CandidateRotation, false, nullptr, ETeleportType::None);

	if (FMath::Abs(ChassisRolloverAngleDeg) >= MaximumRolloverAngleDeg - .05f)
	{
		RolloverAngularVelocityRadPerSec = 0.f;
		bChassisRolloverActive = false;
		bChassisTippedOver = true;
		UE_LOG(LogTemp, Error, TEXT("[R16HD_ROLLOVER] chassis reached fallen state at %.1f degrees; drive and fork controls locked"), ChassisRolloverAngleDeg);
	}
}

bool AAutomatedForklift::IsSupportedLoadFullyInserted() const
{
 if (!LeftForkCollision || !RightForkCollision || SupportedLoadActors.IsEmpty()) return false;
 for (const TWeakObjectPtr<AActor>& Load : SupportedLoadActors)
 {
  const AActor* Pallet = Load.Get();
  if (!Pallet) return false;
  const APallet* Standard = Cast<APallet>(Pallet);
  const AWoodPallet* Wood = Cast<AWoodPallet>(Pallet);
  if (!Standard && !Wood) return false;
  const float Depth = Wood ? AWoodPallet::LengthCm() : 110.f;
  const float MinimumOverlap = Depth * .75f;
  FString Reason;
  if (Standard && !Standard->CanSupportFromForks(LeftForkCollision, RightForkCollision, MinimumOverlap, Reason)) return false;
  if (Wood && !Wood->CanSupportFromForks(LeftForkCollision, RightForkCollision, MinimumOverlap, PalletSupportContactToleranceCm)) return false;
  const float Direction = FVector::DotProduct(GetActorForwardVector(), Pallet->GetActorForwardVector()) >= 0.f ? 1.f : -1.f;
  for (const UBoxComponent* Tine : {LeftForkCollision.Get(), RightForkCollision.Get()})
  {
   const FVector TipWorld = Tine->GetComponentTransform().TransformPosition(FVector(Tine->GetScaledBoxExtent().X, 0.f, 0.f));
   const float TipX = Pallet->GetActorTransform().InverseTransformPosition(TipWorld).X * Direction;
   if (TipX < Depth * .5f - 15.f) return false;
  }
 }
 return true;
}
bool AAutomatedForklift::IsGroundPalletReadyForLift() const
{
 if (!GetWorld() || !LeftForkCollision || !RightForkCollision || !BodyCollision) return false;
 const float FloorZ = GetActorLocation().Z - BodyCollision->GetScaledBoxExtent().Z;
 const float ForkTopZ = FMath::Min(
  LeftForkCollision->GetComponentLocation().Z + LeftForkCollision->GetScaledBoxExtent().Z,
  RightForkCollision->GetComponentLocation().Z + RightForkCollision->GetScaledBoxExtent().Z);
 const auto TipsReachBack = [this](const AActor* Pallet, float Depth)
 {
  const float Direction = FVector::DotProduct(GetActorForwardVector(), Pallet->GetActorForwardVector()) >= 0.f ? 1.f : -1.f;
  for (const UBoxComponent* Tine : {LeftForkCollision.Get(), RightForkCollision.Get()})
  {
   const FVector Tip = Tine->GetComponentTransform().TransformPosition(FVector(Tine->GetScaledBoxExtent().X, 0.f, 0.f));
   if (Pallet->GetActorTransform().InverseTransformPosition(Tip).X * Direction < Depth * .5f - 15.f) return false;
  }
  return true;
 };
 for (TActorIterator<APallet> It(GetWorld()); It; ++It)
 {
  const APallet* Pallet = *It;
  if (Pallet->GetActorLocation().Z > FloorZ + 20.f) continue;
  FString Reason;
  if (Pallet->CanAcceptForkTines(LeftForkCollision, RightForkCollision) &&
      Pallet->CanSupportFromForks(LeftForkCollision, RightForkCollision, 82.5f, Reason) &&
      TipsReachBack(Pallet, 110.f) &&
      Pallet->GetForkSupportSurfaceWorldZ() - ForkTopZ >= -2.f &&
      Pallet->GetForkSupportSurfaceWorldZ() - ForkTopZ <= 9.f) return true;
 }
 for (TActorIterator<AWoodPallet> It(GetWorld()); It; ++It)
 {
  const AWoodPallet* Pallet = *It;
  if (Pallet->IsPlacementPreview() || Pallet->GetActorLocation().Z > FloorZ + 20.f) continue;
  if (Pallet->CanSupportFromForks(LeftForkCollision, RightForkCollision, 75.f, 7.f) &&
      TipsReachBack(Pallet, AWoodPallet::LengthCm())) return true;
 }
 return false;
}
void AAutomatedForklift::BeginRackDrop(const FBox& Deck)
{
	if (SupportedLoadActors.Num() != 1 || !SupportedLoadActors[0].IsValid())
	{
		NavigationStatus = TEXT("선반 하역 중지: 포크 위 팔레트 한 장을 확인해야 합니다");
		return;
	}
	RackDropLoad = SupportedLoadActors[0];
	RackDropDeck = Deck;
	RackDropStart = GetActorLocation();
	RackDropDeadline = GetWorld()->GetTimeSeconds() + 150.f;
	RackDropReleaseLift = -1.f;
	RackDropSettleSince = -1.f;
	RackDropPhase = ERackDropPhase::Lift;
	UE_LOG(LogTemp, Log, TEXT("Rack drop started: shelfZ=%.1f load=%s"), Deck.Max.Z, *GetNameSafe(RackDropLoad.Get()));
	NavigationStatus = TEXT("선반 하역: 받침면에 맞춰 포크 높이 조절");
}

void AAutomatedForklift::UpdateRackDrop(float Dt)
{
	const auto Finish = [this](const TCHAR* Status, bool bSuccess = false)
	{
		RackDropPhase = ERackDropPhase::Idle;
		NavigationStatus = Status;
		if (TransportCoordinator) TransportCoordinator->FinishJob(bSuccess, Status);
		UE_LOG(LogTemp, Warning, TEXT("Rack drop finished: %s"), Status);
	};
	if (IsAutoPickupMotionActive() || !FMath::IsNearlyZero(DriveInput) || !FMath::IsNearlyZero(SteerInput) ||
		!FMath::IsNearlyZero(LiftInput) || !FMath::IsNearlyZero(ReachInput) || !FMath::IsNearlyZero(SideShiftInput))
	{
		Finish(TEXT("선반 하역 취소: 수동 조작"));
		return;
	}
	const double Now = GetWorld()->GetTimeSeconds();
	AActor* Load = RackDropLoad.Get();
	if (!Load || Now >= RackDropDeadline)
	{
		Finish(TEXT("선반 하역 중지: 팔레트 감지 또는 시간 한계"));
		return;
	}
	const APallet* Pallet = Cast<APallet>(Load);
	const AWoodPallet* Wood = Cast<AWoodPallet>(Load);
	if (!Pallet && !Wood)
	{
		Finish(TEXT("선반 하역 중지: 지원하지 않는 팔레트"));
		return;
	}
	const auto& Shapes = Pallet ? Pallet->GetCollisionShapes() : Wood->GetCollisionShapes();
	FBox Bounds(ForceInit);
	for (const UBoxComponent* Shape : Shapes)
		if (Shape && Shape->IsQueryCollisionEnabled()) Bounds += Shape->Bounds.GetBox();
	if (!Bounds.IsValid) { Finish(TEXT("선반 하역 중지: 팔레트 경계 확인 실패")); return; }

	const FVector Center = Bounds.GetCenter();
	const FVector Forward = GetActorForwardVector();
	const double ShelfZ = RackDropDeck.Max.Z;
	const double SideError = FMath::Abs(Center.Y - RackDropDeck.GetCenter().Y);
	const double Advance = FVector::DotProduct(FVector(RackDropDeck.GetCenter().X - Center.X, RackDropDeck.GetCenter().Y - Center.Y, 0), Forward);
	const bool bFits = Bounds.GetSize().X <= RackDropDeck.GetSize().X &&
		Bounds.Min.Y > RackDropDeck.Min.Y && Bounds.Max.Y < RackDropDeck.Max.Y && SideError < 85.0;
	if (!bFits && RackDropPhase != ERackDropPhase::Withdraw && RackDropPhase != ERackDropPhase::Stow)
	{
		RackDropPhase = ERackDropPhase::Idle;
		NavigationStatus = FString::Printf(TEXT("선반 하역 중지: 팔레트 깊이 %.1f / 선반 %.1f cm, 좌우 오차 %.1f cm"),
			Bounds.GetSize().X, RackDropDeck.GetSize().X, SideError);
		UE_LOG(LogTemp, Warning, TEXT("Rack drop fit: load=%s deck=%s heading=%.2f loadYaw=%.2f"),
			*Bounds.ToString(), *RackDropDeck.ToString(), GetActorRotation().Yaw, Load->GetActorRotation().Yaw);
		return;
	}
	if (RackDropPhase == ERackDropPhase::Lift || RackDropPhase == ERackDropPhase::Insert)
	{
		if (!IsSupportedPallet(Load)) { Finish(TEXT("선반 하역 중지: 적재 지지 해제")); return; }
		FCollisionQueryParams Params(SCENE_QUERY_STAT(RackDropOccupancy), false, this);
		Params.AddIgnoredActor(Load);
		FCollisionObjectQueryParams Objects;
		Objects.AddObjectTypesToQuery(ECC_PhysicsBody);
		Objects.AddObjectTypesToQuery(ECC_WorldDynamic);
		const FVector DropCenter(RackDropDeck.GetCenter().X, Center.Y, ShelfZ + Bounds.GetExtent().Z + 4.0);
		if (GetWorld()->OverlapAnyTestByObjectType(DropCenter, FQuat::Identity, Objects,
			FCollisionShape::MakeBox(Bounds.GetExtent()), Params))
		{
			Finish(TEXT("선반 하역 중지: 선택한 자리에 물체가 있습니다"));
			return;
		}
	}
	if (RackDropPhase == ERackDropPhase::Lift)
	{
		const float Error = ShelfZ + 4.0 - Bounds.Min.Z;
		if (LiftCm + Error > RequiredLiftStrokeCm || LiftCm + Error < 0.f)
		{
			Finish(TEXT("선반 하역 중지: 포크 높이 범위 초과"));
			return;
		}
		if (FMath::Abs(Error) > 1.5f)
		{
			const float Rate = Error > 0.f ? Motion.LoadedLiftSpeedCmPerSec : Motion.LoadedLowerSpeedCmPerSec;
			LiftInput = FMath::Clamp(Error / FMath::Max(1.f, Rate * Dt), -.2f, .2f);
			FHitResult Hit;
			if (Error > 0.f && SweepCarriedPallet(GetActorUpVector() * LiftInput * Rate * Dt, TEXT("rack drop lift"), Hit))
			{
				LiftInput = 0.f;
				Finish(TEXT("선반 하역 중지: 팔레트 상승 경로 충돌"));
			}
			return;
		}
		RackDropPhase = ERackDropPhase::Insert;
	}
	if (RackDropPhase == ERackDropPhase::Insert)
	{
		if (Advance > .5)
		{
			const float Step = FMath::Min(static_cast<float>(Advance), 8.f * Dt);
			FHitResult Hit;
			if (SweepCarriedPallet(Forward * Step, TEXT("rack drop insert"), Hit))
			{
				Finish(TEXT("선반 하역 중지: 팔레트 삽입 경로 충돌"));
				return;
			}
			if (Advance <= Dimensions.ReachTravelCm - ReachCm && Motion.ReachSpeedCmPerSec > 0.f)
				ReachInput = Step / FMath::Max(.01f, Motion.ReachSpeedCmPerSec * Dt);
			else
				DriveInput = Step / FMath::Max(.01f, Motion.ForwardSpeedCmPerSec * Dt);
			NavigationStatus = TEXT("선반 하역: 팔레트 삽입 중");
			return;
		}
		if (Bounds.Min.X < RackDropDeck.Min.X || Bounds.Max.X > RackDropDeck.Max.X)
		{
			Finish(TEXT("선반 하역 중지: 팔레트가 받침면 안에 들어오지 않았습니다"));
			return;
		}
		RackDropPhase = ERackDropPhase::Lower;
		UE_LOG(LogTemp, Log, TEXT("Rack drop lowering: lift=%.1f bottom=%.1f shelf=%.1f"), LiftCm, Bounds.Min.Z, ShelfZ);
	}
	if (RackDropPhase == ERackDropPhase::Lower)
	{
		NavigationStatus = TEXT("선반 하역: 팔레트 안착 확인 중");
		if (Bounds.Min.Z < ShelfZ - 3.0 || Bounds.Min.Z > ShelfZ + 10.0)
		{
			Finish(TEXT("선반 하역 중지: 팔레트 높이가 받침면에서 벗어났습니다"));
			return;
		}
		if (Bounds.Min.Z <= ShelfZ + 2.0)
		{
			if (RackDropReleaseLift < 0.f) RackDropReleaseLift = LiftCm - 3.5f;
			if (LiftCm <= RackDropReleaseLift + .3f && !IsSupportedPallet(Load))
			{
				if (RackDropSettleSince < 0.f) RackDropSettleSince = Now;
				if (Now - RackDropSettleSince < .5) return;
				RackDropPhase = ERackDropPhase::Withdraw;
				UE_LOG(LogTemp, Log, TEXT("Rack drop withdrawing: lift=%.1f reach=%.1f"), LiftCm, ReachCm);
			}
			else RackDropSettleSince = -1.f;
		}
		if (RackDropPhase == ERackDropPhase::Lower)
		{
			LiftInput = -.12f;
			return;
		}
	}
	if (RackDropPhase == ERackDropPhase::Withdraw)
	{
		NavigationStatus = TEXT("선반 하역: 리치 복귀 및 후진");
		if (IsSupportedPallet(Load) || Bounds.Min.Z < ShelfZ - 3.0)
		{
			Finish(TEXT("선반 하역 중지: 팔레트 안착 상태를 확인하세요"));
			return;
		}
		if (ReachCm > 1.f) { ReachInput = -.4f; return; }
		if (FVector::DotProduct(GetActorLocation() - RackDropStart, Forward) > -60.f)
		{
			DriveInput = -20.f / FMath::Max(20.f, Motion.ReverseSpeedCmPerSec);
			return;
		}
		RackDropPhase = ERackDropPhase::Stow;
	}
	if (LiftCm > 25.f) { LiftInput = -.4f; return; }
	Finish(TEXT("선반 하역 완료: 팔레트 안착 및 포크 이탈"), true);
}

void AAutomatedForklift::UpdateRackHeight(float Dt)
{
	RackHeightCommand = 0.f;
	if (!RackHeightTarget.IsSet()) return;
	const auto Finish = [this](const TCHAR* Status)
	{
		RackHeightTarget.Reset();
		NavigationStatus = Status;
	};
	if (bNavigationActive || IsAutoPickupMotionActive() || TransportPhase != ETransportPhase::None ||
		!FMath::IsNearlyZero(DriveInput) || !FMath::IsNearlyZero(SteerInput) ||
		!FMath::IsNearlyZero(LiftInput) || !FMath::IsNearlyZero(ReachInput) || !FMath::IsNearlyZero(SideShiftInput))
	{
		Finish(TEXT("포크 높이 맞춤 취소: 조작 입력"));
		return;
	}
	if (bIsLoaded || CarriedPallet)
	{
		Finish(TEXT("포크 높이 맞춤 중지: 포크에 팔레트가 있습니다"));
		return;
	}
	if (GetWorld()->GetTimeSeconds() - RackHeightStarted > (RackHeightStableFrames >= 3 ? 30.f : 8.f))
	{
		Finish(RackHeightStableFrames >= 3 ? TEXT("포크 높이 맞춤 시간 초과") : TEXT("RGB-D 인식 실패: 카메라 시야·삽입구를 확인하세요"));
		return;
	}
	if (RackHeightStableFrames < 3)
	{
		if (LastProcessedSensorFrameId <= RackHeightFrame) return;
		RackHeightFrame = LastProcessedSensorFrameId;
		const auto& Detection = OpeningDetection;
		const FVector Opening = ForkCarriage->GetComponentTransform().TransformPosition(Detection.OpeningCenterInForkCm);
		const FBox& Deck = RackHeightTarget.GetValue();
		float Tip, Advance, Reach, Chassis, Lateral, Correction;
		if (!Detection.bValid || !Detection.bDepthValid ||
			FMath::Abs(Opening.Y - Deck.GetCenter().Y) > 75.f ||
			Opening.X < Deck.Min.X - 50.f || Opening.X > Deck.Max.X + 50.f ||
			Opening.Z < Deck.Max.Z || Opening.Z > Deck.Max.Z + 30.f ||
			!ComputeAutoInsertionGeometry(Detection, Tip, Advance, Reach, Chassis, Lateral, Correction))
		{
			RackHeightStableFrames = 0;
			return;
		}
		const float Target = LiftCm + Correction;
		if (!FMath::IsFinite(Target) || Target < 0.f || Target > RequiredLiftStrokeCm)
		{
			Finish(TEXT("선택한 자리의 높이가 포크 이동 범위를 벗어났습니다"));
			return;
		}
		RackHeightStableFrames = RackHeightStableFrames > 0 && FMath::Abs(Target - RackMeasuredLift) <= 2.f
			? RackHeightStableFrames + 1 : 1;
		RackMeasuredLift = Target;
		if (RackHeightStableFrames < 3) return;
	}
	const float Error = RackMeasuredLift - LiftCm;
	if (FMath::Abs(Error) <= 1.f)
	{
		Finish(TEXT("카메라로 확인한 삽입구 높이에 포크 정렬 완료"));
		return;
	}
	const float Rate = Error > 0.f ? Motion.UnloadedLiftSpeedCmPerSec : Motion.UnloadedLowerSpeedCmPerSec;
	RackHeightCommand = FMath::Clamp(Error / FMath::Max(1.f, Rate * Dt), -.4f, .4f);
	NavigationStatus = FString::Printf(TEXT("포크 높이 맞춤 중 %.0f / %.0f cm"), LiftCm, RackMeasuredLift);
}

void AAutomatedForklift::ApplyKinematicForkControls(float Dt)
{

	const bool bAuto = IsAutoPickupMotionActive();
	LastAppliedLiftInput = bAuto ? AutoLiftInput : (bNavigationPickupLowering ? NavigationPickupLiftCommand : (RackHeightTarget.IsSet() ? RackHeightCommand : LiftInput));
	LastAppliedReachInput = bAuto ? AutoReachInput : ReachInput;
	LastAppliedSideShiftInput = bAuto ? AutoSideShiftInput : SideShiftInput;
	if (bOverRatedCapacity || (bStabilityLimitActive && CurrentStabilityMarginCm <= 0.f))
	{
		if (LastAppliedLiftInput > 0.f) LastAppliedLiftInput = 0.f;
		if (LastAppliedReachInput > 0.f) LastAppliedReachInput = 0.f;
	}
	const float LiftRate = LastAppliedLiftInput >= 0.f ? (bIsLoaded ? Motion.LoadedLiftSpeedCmPerSec : Motion.UnloadedLiftSpeedCmPerSec) : (bIsLoaded ? Motion.LoadedLowerSpeedCmPerSec : Motion.UnloadedLowerSpeedCmPerSec);
	float DesiredLift = FMath::Clamp(LiftCm + LastAppliedLiftInput * LiftRate * Dt, 0.f, RequiredLiftStrokeCm);
	float DesiredReach = FMath::Clamp(ReachCm + LastAppliedReachInput * Motion.ReachSpeedCmPerSec * Dt, 0.f, Dimensions.ReachTravelCm);
	float DesiredSide = FMath::Clamp(SideShiftCm + LastAppliedSideShiftInput * Motion.SideShiftSpeedCmPerSec * Dt, -Dimensions.ForkSideShiftCm, Dimensions.ForkSideShiftCm);

	if (IsForkAxisMotionBlockedByFixedObstacle(GetActorUpVector() * (DesiredLift - LiftCm), TEXT("kinematic lift fixed-obstacle sweep"))) DesiredLift = LiftCm;
	if (IsForkAxisMotionBlockedByFixedObstacle(GetActorForwardVector() * (DesiredReach - ReachCm), TEXT("kinematic reach fixed-obstacle sweep"))) DesiredReach = ReachCm;
	if (IsForkAxisMotionBlockedByFixedObstacle(GetActorRightVector() * (DesiredSide - SideShiftCm), TEXT("kinematic side-shift fixed-obstacle sweep"))) DesiredSide = SideShiftCm;
	LiftCm = DesiredLift;
	ReachCm = DesiredReach;
	SideShiftCm = DesiredSide;
	LiftCarriage->SetRelativeLocation(FVector(0.f, 0.f, LiftCm));
	ReachCarriage->SetRelativeLocation(FVector(ReachCm, 0.f, 0.f));
	ForkCarriage->SetRelativeLocation(FVector(0.f, SideShiftCm, 0.f));
	UpdateMastVisuals(LiftCm);
	ActuatorDebugStatus = FString::Printf(TEXT("KINEMATIC | ForkTop %.1f / %.1fcm | E/Q %.1f | R/F %.1f / %.1f | Z/C %.1f%s%s"), GetForkTopHeightAboveGroundCm(), MaximumForkTopHeightAboveGroundCm, LiftCm, ReachCm, Dimensions.ReachTravelCm, SideShiftCm, bOverRatedCapacity ? TEXT(" | OVER CAPACITY: lift/reach out locked") : TEXT(""), bStabilityLimitActive ? *FString::Printf(TEXT(" | stability margin %.1fcm"), CurrentStabilityMarginCm) : TEXT(""));
}

FString AAutomatedForklift::AutoPickupStateToString(EAutoPickupState State)
{

	switch (State) { case EAutoPickupState::Idle: return TEXT("대기"); case EAutoPickupState::Detecting: return TEXT("인식 중"); case EAutoPickupState::Approaching: return TEXT("접근·방향 정렬 중"); case EAutoPickupState::Aligning: return TEXT("포크 정렬 중"); case EAutoPickupState::Inserting: return TEXT("삽입 중"); case EAutoPickupState::Lifting: return TEXT("인양 중"); case EAutoPickupState::Complete: return TEXT("완료"); case EAutoPickupState::Stopped: return TEXT("중지"); default: return TEXT("실패"); }
}

bool AAutomatedForklift::IsAutoPickupMotionActive() const
{
	return AutoPickupState == EAutoPickupState::Detecting || AutoPickupState == EAutoPickupState::Approaching || AutoPickupState == EAutoPickupState::Aligning || AutoPickupState == EAutoPickupState::Inserting || AutoPickupState == EAutoPickupState::Lifting;
}

float AAutomatedForklift::GetForkTipAheadOfSensorCm() const
{
	if (!LeftForkCollision || !RightForkCollision || !PalletSensorCapture) return 0.f;
	const FVector LeftTip = LeftForkCollision->GetComponentTransform().TransformPosition(FVector(LeftForkCollision->GetScaledBoxExtent().X, 0.f, 0.f));
	const FVector RightTip = RightForkCollision->GetComponentTransform().TransformPosition(FVector(RightForkCollision->GetScaledBoxExtent().X, 0.f, 0.f));
	return FVector::DotProduct((LeftTip + RightTip) * .5f - PalletSensorCapture->GetComponentLocation(), PalletSensorCapture->GetForwardVector());
}

bool AAutomatedForklift::ComputeAutoInsertionGeometry(const FOpeningDetection& Detection, float& OutForkTipToFrontCm, float& OutRemainingForkAdvanceCm, float& OutReachRemainingCm, float& OutChassisAdvanceCm, float& OutLateralErrorCm, float& OutLiftCorrectionCm, bool* OutHeightTargetValid) const
{
	OutForkTipToFrontCm = OutRemainingForkAdvanceCm = OutReachRemainingCm = OutChassisAdvanceCm = OutLateralErrorCm = OutLiftCorrectionCm = -BIG_NUMBER;
	if (OutHeightTargetValid) *OutHeightTargetValid = false;
	if (!Detection.bDepthValid || !ForkCarriage || !LeftForkCollision || !RightForkCollision) return false;
	const FTransform ForkFrame = ForkCarriage->GetComponentTransform();
	const auto ToFork = [&ForkFrame](const FVector& World) { return ForkFrame.InverseTransformPosition(World); };
	const FVector LeftTip = ToFork(LeftForkCollision->GetComponentTransform().TransformPosition(FVector(LeftForkCollision->GetScaledBoxExtent().X, 0.f, 0.f)));
	const FVector RightTip = ToFork(RightForkCollision->GetComponentTransform().TransformPosition(FVector(RightForkCollision->GetScaledBoxExtent().X, 0.f, 0.f)));
	const FVector LeftTop = ToFork(LeftForkCollision->GetComponentTransform().TransformPosition(FVector(0.f, 0.f, LeftForkCollision->GetScaledBoxExtent().Z)));
	const FVector RightTop = ToFork(RightForkCollision->GetComponentTransform().TransformPosition(FVector(0.f, 0.f, RightForkCollision->GetScaledBoxExtent().Z)));
	const FVector TipMid = (LeftTip + RightTip) * .5f;
	const float ForkTopZ = (LeftTop.Z + RightTop.Z) * .5f;

	// All values here are ForkCarriage-local centimetres.  The optical-axis
	// SceneDepth was already unprojected into this frame by
	// UpdateDepthForOpeningDetection, so there is no camera-axis/reach-axis mix.
	OutForkTipToFrontCm = Detection.OpeningCenterInForkCm.X - TipMid.X;
	// The Chaos support test requires deep overlap, not merely that the tips
	// enter the front openings.  Keep all but 10cm of each real tine inside,
	// even if an older level instance still serializes the prior shallow value.
	const float VerifiedInsertionDepthCm = FMath::Max(AutoRequiredInsertionCm, Dimensions.ForkLengthCm - 10.f);
	OutRemainingForkAdvanceCm = FMath::Max(0.f, OutForkTipToFrontCm + VerifiedInsertionDepthCm);
	OutReachRemainingCm = FMath::Max(0.f, Dimensions.ReachTravelCm - ReachCm);
	OutChassisAdvanceCm = FMath::Max(0.f, OutRemainingForkAdvanceCm - OutReachRemainingCm);
	OutLateralErrorCm = Detection.OpeningCenterInForkCm.Y - TipMid.Y;
	float AllowedMin, AllowedMax, CurrentForkTop, TargetLift;
	if (!ComputeOpeningHeightAlignment(Detection, AllowedMin, AllowedMax, CurrentForkTop, TargetLift)) return false;
	// This correction and the actuator range check below share the same
	// carriage-local fork-top reference.  Do not mix the camera's local Z with
	// the absolute lift stroke.
	const bool bTargetValid = FMath::IsFinite(TargetLift) && TargetLift > -BIG_NUMBER * .5f;
	if (OutHeightTargetValid) *OutHeightTargetValid = bTargetValid;
	if (bTargetValid) OutLiftCorrectionCm = TargetLift - LiftCm;
	return true;
}

bool AAutomatedForklift::ComputeOpeningHeightAlignment(const FOpeningDetection& Detection, float& OutAllowedForkTopMinCm, float& OutAllowedForkTopMaxCm, float& OutCurrentForkTopLocalCm, float& OutTargetLiftStrokeCm) const
{
	OutAllowedForkTopMinCm = OutAllowedForkTopMaxCm = OutCurrentForkTopLocalCm = OutTargetLiftStrokeCm = -BIG_NUMBER;
	if (!Detection.bDepthValid || !ForkCarriage || !LeftForkCollision || !RightForkCollision) return false;
	const FTransform ForkFrame = ForkCarriage->GetComponentTransform();
	const auto ToFork = [&ForkFrame](const FVector& World) { return ForkFrame.InverseTransformPosition(World); };
	const FVector LeftTop = ToFork(LeftForkCollision->GetComponentTransform().TransformPosition(FVector(0.f, 0.f, LeftForkCollision->GetScaledBoxExtent().Z)));
	const FVector RightTop = ToFork(RightForkCollision->GetComponentTransform().TransformPosition(FVector(0.f, 0.f, RightForkCollision->GetScaledBoxExtent().Z)));
	OutCurrentForkTopLocalCm = (LeftTop.Z + RightTop.Z) * .5f;
	const float LeftHeight = Detection.LeftMeasuredOpeningHeightCm > 1.f ? Detection.LeftMeasuredOpeningHeightCm : (Detection.MeasuredOpeningHeightCm > 1.f ? Detection.MeasuredOpeningHeightCm : VisionKnownOpeningHeightCm);
	const float RightHeight = Detection.RightMeasuredOpeningHeightCm > 1.f ? Detection.RightMeasuredOpeningHeightCm : (Detection.MeasuredOpeningHeightCm > 1.f ? Detection.MeasuredOpeningHeightCm : VisionKnownOpeningHeightCm);
	const FVector LeftCenter = Detection.LeftMeasuredOpeningHeightCm > 1.f ? Detection.LeftOpeningCenterInForkCm : Detection.OpeningCenterInForkCm;
	const FVector RightCenter = Detection.RightMeasuredOpeningHeightCm > 1.f ? Detection.RightOpeningCenterInForkCm : Detection.OpeningCenterInForkCm;
	OutAllowedForkTopMinCm = FMath::Max(LeftCenter.Z - LeftHeight*.5f + AutoForkOpeningBottomClearanceCm + Dimensions.ForkThicknessCm, RightCenter.Z - RightHeight*.5f + AutoForkOpeningBottomClearanceCm + Dimensions.ForkThicknessCm);
	OutAllowedForkTopMaxCm = FMath::Min(LeftCenter.Z + LeftHeight*.5f - AutoForkOpeningBottomClearanceCm, RightCenter.Z + RightHeight*.5f - AutoForkOpeningBottomClearanceCm);
	if (OutAllowedForkTopMinCm > OutAllowedForkTopMaxCm) return true;

	// The limits above already include the fork thickness and both requested
	// vertical clearances.  Convert that *local fork-top* interval into the
	// absolute lift-stroke interval, then intersect it with real actuator travel.
	// Choosing the midpoint of the optical interval is actively harmful when the
	// fork is already valid: it can demand a negative stroke just to centre it.
	// RGB-D height carries sub-centimetre quantisation/noise.  A fork top within
	// the controller's existing vertical tolerance is an acceptable physical
	// fit, not a reason to command an impossible negative stroke.
	const float DistanceToAllowedLocal = OutCurrentForkTopLocalCm < OutAllowedForkTopMinCm ? OutAllowedForkTopMinCm - OutCurrentForkTopLocalCm : (OutCurrentForkTopLocalCm > OutAllowedForkTopMaxCm ? OutCurrentForkTopLocalCm - OutAllowedForkTopMaxCm : 0.f);
	if (DistanceToAllowedLocal <= AutoVerticalToleranceCm)
	{
		OutTargetLiftStrokeCm = LiftCm;
		return true;
	}

	const float RequestedLiftMin = LiftCm + (OutAllowedForkTopMinCm - OutCurrentForkTopLocalCm);
	const float RequestedLiftMax = LiftCm + (OutAllowedForkTopMaxCm - OutCurrentForkTopLocalCm);
	const float ReachableLiftMin = FMath::Max(0.f, RequestedLiftMin);
	const float ReachableLiftMax = FMath::Min(RequiredLiftStrokeCm, RequestedLiftMax);
	if (ReachableLiftMin > ReachableLiftMax)
	{
		// Preserve the impossible result for the caller's explicit physical-range
		// gate; never clamp to zero and pretend the opening is reachable.
		OutTargetLiftStrokeCm = -BIG_NUMBER;
		return true;
	}

	// Keep a currently valid height untouched.  Otherwise choose the nearest
	// point of the real/interpreted intersection, not an arbitrary midpoint.
	OutTargetLiftStrokeCm = FMath::Clamp(LiftCm, ReachableLiftMin, ReachableLiftMax);
	return true;
}

void AAutomatedForklift::UpdateLockedTargetWorldMeasurement(const FOpeningDetection& Detection)
{
	if (!Detection.bDepthValid || !ForkCarriage) return;
	const FTransform ForkFrame = ForkCarriage->GetComponentTransform();
	LockedTargetFrontWorld = ForkFrame.TransformPosition(Detection.OpeningCenterInForkCm);
	LockedTargetLeftWorld = ForkFrame.TransformPosition(Detection.LeftOpeningCenterInForkCm);
	LockedTargetRightWorld = ForkFrame.TransformPosition(Detection.RightOpeningCenterInForkCm);
	bLockedTargetWorldValid = true;
	if (PalletSensorCapture)
	{
		const float ReprojectedSensorX = PalletSensorCapture->GetComponentTransform().InverseTransformPosition(LockedTargetFrontWorld).X;
		UE_LOG(LogTemp, Log, TEXT("[R16HD_DEPTH_LOCK] sensorFrame=%d rawFrontZ=%.2fcm reprojectedSensorX=%.2fcm delta=%.2fcm ray=%.2fcm"), SensorFrameId, Detection.FrontOpticalDepthCm, ReprojectedSensorX, FMath::Abs(ReprojectedSensorX - Detection.FrontOpticalDepthCm), Detection.FrontRayDistanceCm);
	}
}

bool AAutomatedForklift::BuildLockedTargetOdometryPrediction(FOpeningDetection& OutPrediction) const
{
	if (!bLockedTargetWorldValid || !ForkCarriage || !PalletSensorCapture || !LastTrackedOpeningDetection.bControlEligible || !GetWorld()) return false;
	const float ObservationAge = GetWorld()->GetTimeSeconds() - LastTrackedOpeningTime;
	if (ObservationAge < 0.f || ObservationAge > LockedTargetOdometryTimeoutSeconds) return false;

	// The target stays in world space; only its representation moves with the
	// forklift, lift carriage and side-shift.  This is odometry prediction, not
	// a fake new observation: caller status/diagnostics retain the original age.
	OutPrediction = LastTrackedOpeningDetection;
	const FTransform ForkFrame = ForkCarriage->GetComponentTransform();
	OutPrediction.OpeningCenterInForkCm = ForkFrame.InverseTransformPosition(LockedTargetFrontWorld);
	OutPrediction.LeftOpeningCenterInForkCm = ForkFrame.InverseTransformPosition(LockedTargetLeftWorld);
	OutPrediction.RightOpeningCenterInForkCm = ForkFrame.InverseTransformPosition(LockedTargetRightWorld);
	OutPrediction.EstimatedLateralCm = OutPrediction.OpeningCenterInForkCm.Y;
	const FVector TargetInSensor = PalletSensorCapture->GetComponentTransform().InverseTransformPosition(LockedTargetFrontWorld);
	OutPrediction.EstimatedDistanceCm = TargetInSensor.X;
	OutPrediction.FrontOpticalDepthCm = TargetInSensor.X;
	OutPrediction.FrontRayDistanceCm = TargetInSensor.Size();
	OutPrediction.bValid = OutPrediction.bDepthValid = OutPrediction.bControlEligible = TargetInSensor.X > 1.f;
	return OutPrediction.bControlEligible;
}

void AAutomatedForklift::ClearAutomaticCommands()
{
	AutoDriveInput = AutoSteerInput = AutoLiftInput = AutoReachInput = AutoSideShiftInput = 0.f;
}
void AAutomatedForklift::SetAutoPickupState(EAutoPickupState NewState, const FString& Status)
{
	const EAutoPickupState PreviousState = AutoPickupState;
	AutoPickupState = NewState; AutoPickupStatus = Status; AutoPickupStateElapsed = 0.f;
	if (NewState == EAutoPickupState::Aligning && PreviousState == EAutoPickupState::Detecting && OpeningDetection.bControlEligible)
	{
		if (LockedTargetId <= 0) ++LockedTargetId;
		UpdateLockedTargetWorldMeasurement(OpeningDetection);
		UE_LOG(LogTemp, Warning, TEXT("[R16HD_TARGET] id=%d locked frame=%d front=%s confidence=%.2f"), LockedTargetId, SensorFrameId, *LockedTargetFrontWorld.ToString(), OpeningDetection.Confidence);
	}
	if (NewState == EAutoPickupState::Aligning) { AlignmentStableFrames = 0; LastStableAlignmentVisionFrame = -1; }
	if (NewState == EAutoPickupState::Approaching && GetWorld())
	{
		LastApproachDistanceLogSensorFrameId = -1;
		AutoApproachStartLocation = GetActorLocation();
		AutoApproachStartDistanceCm = OpeningDetection.EstimatedDistanceCm;
		LastAutoApproachTravelCm = 0.f;
		LastAutoCameraDistanceCm = OpeningDetection.EstimatedDistanceCm;
		LastAutoForkTipRemainingCm = OpeningDetection.EstimatedDistanceCm - GetForkTipAheadOfSensorCm();
		// The chassis is not driven to a magic camera/fork clearance.  It only
		// closes the distance that the remaining reach stroke cannot cover after
		// the requested physical insertion depth has been reserved.
		float TipToFront, RemainingAdvance, ReachRemaining, ChassisAdvance, Lateral, LiftCorrection;
		if (ComputeAutoInsertionGeometry(OpeningDetection, TipToFront, RemainingAdvance, ReachRemaining, ChassisAdvance, Lateral, LiftCorrection))
		{
			LastAutoForkTipRemainingCm = TipToFront;
			AutoRequiredForkAdvanceCm = RemainingAdvance;
			AutoChassisAdvanceNeededCm = FMath::Max(0.f, TipToFront - AutoApproachForkTipClearanceCm);
			AutoApproachRequiredTravelCm = AutoChassisAdvanceNeededCm;
		}
		else { AutoRequiredForkAdvanceCm = AutoChassisAdvanceNeededCm = AutoApproachRequiredTravelCm = -BIG_NUMBER; }
		AutoApproachPlannedTravelCm = FMath::Max(0.f, AutoChassisAdvanceNeededCm);
		AutoApproachTravelBudgetCm = AutoApproachPlannedTravelCm + 35.f;
		AutoApproachStartForward = GetActorForwardVector();
		AutoApproachReplanCount = 0;
		AutoReachTargetCm = -BIG_NUMBER;
		AutoInsertionStartReachCm = -BIG_NUMBER;
		AutoApproachLastProgressDistanceCm = OpeningDetection.EstimatedDistanceCm;
		AutoApproachLastProgressTime = GetWorld()->GetTimeSeconds();
		bLastAutoApproachBlocked = false;
		FilteredApproachLateralCm = PreviousApproachLateralCm = OpeningDetection.EstimatedLateralCm;
		LastAutoApproachTravelForHeadingCm = 0.f; AutoApproachHeadingErrorRad = 0.f; LastAutoYawDeltaDeg = 0.f;
		bApproachSteeringInDeadband = FMath::Abs(FilteredApproachLateralCm) <= AutoApproachLateralDeadbandCm;
	}
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_AUTO_PICK] target=%d state=%s reason=%s"), LockedTargetId, *AutoPickupStateToString(NewState), *Status);
}
void AAutomatedForklift::CancelAutoPickup(const FString& Reason, bool bFailure)
{
	ClearAutomaticCommands();
	if (bFailure)
	{
		LastAutoFailureReason = Reason;
		LastAutoFailureSensorFrameId = SensorFrameId;
		LastAutoFailureTime = GetWorld() ? GetWorld()->GetTimeSeconds() : -BIG_NUMBER;
	}
	SetAutoPickupState(bFailure ? EAutoPickupState::Failed : EAutoPickupState::Stopped, Reason);
}
void AAutomatedForklift::ToggleAutoPickup()
{
	LastButtonInput = TEXT("시작"); LastButtonClickTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	if (AutoPickupState == EAutoPickupState::Detecting || AutoPickupState == EAutoPickupState::Approaching || AutoPickupState == EAutoPickupState::Aligning || AutoPickupState == EAutoPickupState::Inserting || AutoPickupState == EAutoPickupState::Lifting) { LastButtonInput = TEXT("중지"); CancelAutoPickup(TEXT("사용자가 작업 중지 버튼을 선택"), false); return; }
	if (!bPalletSensorCaptureActive) { SetAutoPickupState(EAutoPickupState::Failed, TEXT("카메라 캡처가 꺼져 있음 — N 키 또는 설정 확인 필요")); return; }
	// Start always permits RGB-D observation.  A non-zero fork height is a
	// measurement/alignment problem, not a reason to suppress the camera path.
	// If a fork is already inside or touching an object, later safety gates hold
	// motion and report that condition rather than lowering blindly.
	if (ReachCm > 3.f) UE_LOG(LogTemp, Warning, TEXT("[R16HD_AUTO_PICK] partial-reach restart: currentReach=%.1fcm; remaining insertion will be recomputed"), ReachCm);
	const AForkliftPlayerController* PickupController = Cast<AForkliftPlayerController>(GetController());
	AutoPickupSelectedPallet = MonitorPickupTarget.IsValid() ? MonitorPickupTarget.Get() : (PickupController ? PickupController->GetSelectedWorkTarget() : nullptr);
	MonitorPickupTarget.Reset();
	bPickupPrepositionLift = false;
	if (AutoPickupSelectedPallet.IsValid() && LeftForkCollision && RightForkCollision)
	{
		// This is only a viewing-height estimate from the selected pallet's
		// collision bounds. Actual openings and insertion clearance still require
		// a fresh RGB-D pair after the camera has moved with the carriage.
		FVector Center, Extent; AutoPickupSelectedPallet->GetActorBounds(true, Center, Extent);
		const float ForkBottom = FMath::Min(LeftForkCollision->Bounds.GetBox().Min.Z, RightForkCollision->Bounds.GetBox().Min.Z);
		float Desired = 0.f;
		if (!GetPickupPrepositionLift(AutoPickupSelectedPallet.Get(), Desired))
		{
			CancelAutoPickup(TEXT("선택 파레트의 예비 촬영 높이가 리프트 범위 밖입니다"), true);
			return;
		}
		// A small negative ground offset means the fork is already near the
		// support, rather than an instruction to drive below the stroke.
		PickupPrepositionLiftTarget = Desired;
		bPickupPrepositionLift = FMath::Abs(PickupPrepositionLiftTarget - LiftCm) > .5f;
		PickupPrepositionLastLift = LiftCm;
		PickupPrepositionLastProgressTime = GetWorld()->GetTimeSeconds();
		UE_LOG(LogTemp, Warning, TEXT("[R16HD_PICKUP_PREHEIGHT] target=%s palletBottom=%.2f forkBottom=%.2f lift=%.2f targetLift=%.2f stroke=%.2f active=%d"), *GetNameSafe(AutoPickupSelectedPallet.Get()), Center.Z-Extent.Z, ForkBottom, LiftCm, PickupPrepositionLiftTarget, RequiredLiftStrokeCm, bPickupPrepositionLift);
	}
	const int32 ProcessedCaptureBeforeStart = LastProcessedSensorFrameId;
	const int32 AnalysisSequenceBeforeStart = LastVisionFrameNumber;
	++AutoPickupAttemptId;
	bDetectionBackoutActive = bDetectionBackoutAttempted = false;
	bDetectionBackoutReacquiringLockedTarget = false;
	AutoPickupRecoveryBackoutAttempts = 0;
	InitialOpeningSearchBackouts = 0; InitialSearchYawStartDeg = InitialSearchYawOffsetDeg = 0.f;
	bDetectionSearchOriginValid = AutoPickupSelectedPallet.IsValid();
	if (bDetectionSearchOriginValid)
	{
		DetectionSearchOrigin = GetActorLocation();
		DetectionSearchTargetAnchor = AutoPickupSelectedPallet->GetActorLocation();
		DetectionSearchMaxRadiusCm = FMath::Max(1800.f, FVector::Dist2D(DetectionSearchOrigin, DetectionSearchTargetAnchor) + 1200.f);
	}
	ClearAutomaticCommands();
	LastAutoFailureReason.Reset(); LastAutoFailureSensorFrameId = -1; LastAutoFailureTime = -BIG_NUMBER;
	bSavedLastValidVisionArtifact = bSavedFirstVisionFailureArtifact = false; LastSuccessfulVisionPixels.Reset();
	LastTrackedOpeningDetection = FOpeningDetection(); LastTrackedOpeningTime = -BIG_NUMBER; LastTrackedActorLocation = FVector::ZeroVector; LastTrackedOpeningSeparationPx = 0.f; LockedTargetMissFrames = 0;
	LockedTargetId = 0; LockedTargetFrontWorld = LockedTargetLeftWorld = LockedTargetRightWorld = FVector::ZeroVector; bLockedTargetWorldValid = false; bLastVisionPartialTargetEvidence = false; TrackingRecoveryStartTime = -BIG_NUMBER; TrackingRecoveryAccumulatedSeconds = 0.f; TrackingRecoveryStableFrames = 0; TrackingRecoveryLastAnalysisFrame = -1; TrackingRecoveryRecentObservations = 0; bResumeAlignmentAfterTracking = false;
	FilteredApproachLateralCm = PreviousApproachLateralCm = AutoApproachHeadingErrorRad = 0.f; LastAutoApproachTravelForHeadingCm = 0.f; LastAutoYawDeltaDeg = AutoApproachAccumulatedYawDeg = 0.f; bApproachSteeringInDeadband = false; LastStableOpeningVisionFrame = LastStableAlignmentVisionFrame = LastHeightDecisionSensorFrameId = -1; InvalidHeightRangeVisionFrames = 0; LastVisionTotalMs = LastVisionMaxMs = 0.f;
	OpeningStableFrames = AlignmentStableFrames = 0; LastVisionCandidateCount = -1; LastVisionFrameNumber = 0; LastProcessedSensorFrameId = -1; LastVisionSuccessSensorFrameId = FirstVisionFailureAfterSuccessSensorFrameId = -1; LastVisionProcessTime = -BIG_NUMBER; bLastVisionReadSucceeded = bLastVisionHadValidPair = false; LastPixelReadStatus = TEXT("카메라 프레임 대기"); LastAlignmentLateralErrorCm = LastAlignmentLiftCorrectionCm = LastMeasuredOpeningBottomCm = LastMeasuredOpeningTopCm = LastAllowedForkTopMinCm = LastAllowedForkTopMaxCm = LastForkTopLocalCm = LastHeightTargetLiftCm = LastAutoInsertionTravelCm = LastAutoApproachTravelCm = LastAutoCameraDistanceCm = LastAutoForkTipRemainingCm = AutoApproachRequiredTravelCm = AutoApproachPlannedTravelCm = AutoApproachTravelBudgetCm = AutoRequiredForkAdvanceCm = AutoChassisAdvanceNeededCm = AutoReachTargetCm = AutoInsertionStartReachCm = LastPhysicalPalletRiseCm = AutoRequiredForwardTravelCm = AutoMaximumForwardTravelCm = -BIG_NUMBER; bPreApproachHeightAlignment = false; AutoApproachReplanCount = 0; bLastAutoDriveBlocked = bLastAutoApproachBlocked = bLastPhysicalPalletContact = false;
	// A button press starts a new operation, not a new sensor stream.  Never
	// reprocess the same capture or renumber analysis frames as a result.
	LastProcessedSensorFrameId = ProcessedCaptureBeforeStart;
	LastVisionFrameNumber = AnalysisSequenceBeforeStart;
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_RECOVERY] start attempt=%d capture=%d analysis=%d time=%.3f target=%s"), AutoPickupAttemptId, LastProcessedSensorFrameId, LastVisionFrameNumber, GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f, *GetNameSafe(AutoPickupSelectedPallet.Get()));
	SetAutoPickupState(EAutoPickupState::Detecting, TEXT("시작 버튼 입력됨 — 안정적인 삽입구 쌍 영상 대기 중"));
}

void AAutomatedForklift::NotifyAutoPickupButtonClick(bool bInsideButton, const FVector2D& ScreenPosition)
{
	LastButtonClickTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	LastButtonInput = bInsideButton ? TEXT("버튼 영역 클릭") : TEXT("버튼 밖 좌클릭");
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_AUTO_PICK_UI] forklift=%s click=(%.0f,%.0f) inside=%d state=%s"), *GetName(), ScreenPosition.X, ScreenPosition.Y, bInsideButton, *AutoPickupStateToString(AutoPickupState));
	if (bInsideButton) ToggleAutoPickup();
}

void AAutomatedForklift::GetAutoPickupDiagnosticLines(TArray<FString>& OutLines) const
{
	OutLines.Reset(); const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	const auto AgeText = [Now](float Time) { return Time <= -BIG_NUMBER * .5f ? FString(TEXT("미측정")) : FString::Printf(TEXT("%.1fs"), FMath::Max(0.f, Now - Time)); };
	const auto ValueText = [](float Value, const TCHAR* Unit) { return Value <= -BIG_NUMBER * .5f ? FString(TEXT("미측정")) : FString::Printf(TEXT("%.1f%s"), Value, Unit); };
	OutLines.Add(FString::Printf(TEXT("상태: %s"), *AutoPickupStateToString(AutoPickupState)));
	OutLines.Add(FString::Printf(TEXT("시도: #%d / 센서 frame %d / 분석 frame %d / 성공 %d / 첫실패 %d"), AutoPickupAttemptId, SensorFrameId, LastProcessedSensorFrameId, LastVisionSuccessSensorFrameId, FirstVisionFailureAfterSuccessSensorFrameId));
	OutLines.Add(FString::Printf(TEXT("버튼: %s (%s 전)"), *LastButtonInput, *AgeText(LastButtonClickTime)));
	OutLines.Add(FString::Printf(TEXT("단계: %.1fs — %s"), AutoPickupStateElapsed, *AutoPickupStatus));
	OutLines.Add(FString::Printf(TEXT("영상: 캡처 %s / RT %s / 처리 #%d (%s 전) / 픽셀 %s"), bPalletSensorCaptureActive ? TEXT("켜짐") : TEXT("꺼짐"), PalletSensorRenderTarget ? TEXT("유효") : TEXT("없음"), LastVisionFrameNumber, *AgeText(LastVisionProcessTime), *LastPixelReadStatus));
	OutLines.Add(LastRgbReadStatistics);
	OutLines.Add(FString::Printf(TEXT("Depth: %s / frame %d / 유효픽셀 %d / 범위 %s..%s / %s"), bDepthFrameValid ? TEXT("수신됨") : TEXT("미수신"), DepthFrameId, DepthValidPixelCount, *ValueText(DepthObservedMinimumCm,TEXT("cm")), *ValueText(DepthObservedMaximumCm,TEXT("cm")), *LastDepthReadStatus));
	OutLines.Add(FString::Printf(TEXT("탐색: 16x16 색상 영역 병합 / 원본 2px 정밀 / 후보 ROI 시작 %s"), LastVisionSearchStartY >= 0 ? *FString::FromInt(LastVisionSearchStartY * 2) : TEXT("미측정")));
	const bool bCurrentDisplayObservation = OpeningDetection.bValid && OpeningDetection.bControlEligible && OpeningDetection.TimestampSeconds > -BIG_NUMBER*.5f && Now-OpeningDetection.TimestampSeconds <= VisionMaximumFrameAgeSeconds;
	OutLines.Add(FString::Printf(TEXT("인식: 후보 %s / 현재 쌍 %s / 신뢰도 %s / 최초 잠금 %d/3%s"), LastVisionCandidateCount >= 0 ? *FString::FromInt(LastVisionCandidateCount) : TEXT("미측정"), bCurrentDisplayObservation ? TEXT("유효") : TEXT("없음/보류"), bCurrentDisplayObservation ? *FString::Printf(TEXT("%.2f"), OpeningDetection.Confidence) : TEXT("미측정"), OpeningStableFrames, AutoPickupState == EAutoPickupState::Failed ? TEXT(" / 작업 실패 후 화면 관측") : TEXT("")));
	OutLines.Add(FString::Printf(TEXT("Gates: RGB pair=%s | depth/front=%s | control=%s | tracked=%s | height range=%s | motion=%s"), bLastVisionHadValidPair ? TEXT("valid") : TEXT("missing"), OpeningDetection.bDepthValid ? TEXT("measured") : TEXT("missing"), OpeningDetection.bControlEligible ? TEXT("eligible") : TEXT("held"), LastTrackedOpeningDetection.bValid ? TEXT("locked") : TEXT("none"), LastAllowedForkTopMinCm <= LastAllowedForkTopMaxCm ? TEXT("feasible") : TEXT("re-measure"), IsAutoPickupMotionActive() ? TEXT("permitted") : TEXT("held")));
	OutLines.Add(FString::Printf(TEXT("Target: id=%d | tracking=%s | current=%s | last-observation=%s"), LockedTargetId, bLastVisionPartialTargetEvidence ? TEXT("partial/reacquire") : (LastTrackedOpeningDetection.bValid ? TEXT("locked") : TEXT("none")), OpeningDetection.bControlEligible ? TEXT("RGB-D") : TEXT("not usable"), *AgeText(LastTrackedOpeningTime)));
	OutLines.Add(FString::Printf(TEXT("Depth pixels: valid=%d invalid=%d below=%d above=%d"), DepthValidPixelCount, DepthInvalidPixelCount, DepthBelowRangePixelCount, DepthAboveRangePixelCount));
	OutLines.Add(FString::Printf(TEXT("RGB-D sync: cycle RGB %d / depth %d / captured pose delta %.3fcm %.3fdeg"),
		RgbCaptureId, DepthCaptureId, LastRgbDepthCapturePositionDeltaCm, LastRgbDepthCaptureRotationDeltaDeg));
	OutLines.Add(FString::Printf(TEXT("Vision ms: total %.1f rgb %.1f depth %.1f coarse %.1f fine %.1f max %.1f"), LastVisionTotalMs, LastVisionRgbReadMs, LastVisionDepthReadMs, LastVisionCoarseMs, LastVisionFineMs, LastVisionMaxMs));
	if (!LastAutoFailureReason.IsEmpty()) OutLines.Add(FString::Printf(TEXT("Last auto failure: frame %d age %s — %s"), LastAutoFailureSensorFrameId, *AgeText(LastAutoFailureTime), *LastAutoFailureReason));
	const bool bObservationFresh = OpeningDetection.bValid && OpeningDetection.bControlEligible && OpeningDetection.TimestampSeconds > -BIG_NUMBER*.5f && Now-OpeningDetection.TimestampSeconds <= VisionMaximumFrameAgeSeconds;
	OutLines.Add(FString::Printf(TEXT("관측: %s / 현재 프레임 경과 %s / 마지막 잠금 경과 %s"), bObservationFresh ? TEXT("현재 RGB-D") : TEXT("오래됨/미측정"), *AgeText(OpeningDetection.TimestampSeconds), *AgeText(LastTrackedOpeningTime)));
	OutLines.Add(FString::Printf(TEXT("검출 단계: %s"), *LastVisionStageStatus));
	if (VisionPairDiagnostics.IsEmpty()) OutLines.Add(TEXT("쌍 판정: 미측정 또는 후보 부족"));
	else for (int32 Index = FMath::Max(0, VisionPairDiagnostics.Num()-2); Index < VisionPairDiagnostics.Num(); ++Index) OutLines.Add(VisionPairDiagnostics[Index]);
	if (bDetailedSensorDiagnostics)
	{
		for (int32 Index = FMath::Max(0, VisionSubdivisionDiagnostics.Num()-3); Index < VisionSubdivisionDiagnostics.Num(); ++Index) OutLines.Add(VisionSubdivisionDiagnostics[Index]);
	}
	OutLines.Add(FString::Printf(TEXT("정렬: 좌우 %s / 높이 %s / 명령 E/Q %.2f Z/C %.2f / 실제 높이 %.1f 좌우 %.1f"), *ValueText(LastAlignmentLateralErrorCm, TEXT("cm")), *ValueText(LastAlignmentLiftCorrectionCm, TEXT("cm")), LiftInput, SideShiftInput, LiftCm, SideShiftCm));
	OutLines.Add(FString::Printf(TEXT("접근: 명령 W/S %.2f 조향 %.2f / 실제속도 %.1fcm/s / 누적 %s / 시작계획 %s / 현재잔여 %s / 한계 %s / 재계획 %d / 차단 %s"), LastAppliedDriveInput, LastAppliedSteerInput, CurrentForwardSpeedCmPerSec, *ValueText(LastAutoApproachTravelCm, TEXT("cm")), *ValueText(AutoApproachPlannedTravelCm, TEXT("cm")), *ValueText(AutoApproachRequiredTravelCm, TEXT("cm")), *ValueText(AutoApproachTravelBudgetCm, TEXT("cm")), AutoApproachReplanCount, bLastAutoApproachBlocked ? TEXT("예") : TEXT("아니오")));
	const float ReachRemaining = FMath::Max(0.f, Dimensions.ReachTravelCm - ReachCm);
	OutLines.Add(FString::Printf(TEXT("거리: 카메라 %s / 포크끝-전면 %s"), *ValueText(LastAutoCameraDistanceCm, TEXT("cm")), *ValueText(LastAutoForkTipRemainingCm, TEXT("cm"))));
	OutLines.Add(FString::Printf(TEXT("계획: 필요 포크전진 %s (잔여+삽입) / R/F 잔여 %.1fcm / 차체 추가접근 %s"), *ValueText(AutoRequiredForkAdvanceCm, TEXT("cm")), ReachRemaining, *ValueText(AutoChassisAdvanceNeededCm, TEXT("cm"))));
	OutLines.Add(FString::Printf(TEXT("정렬 RGB-D: 좌우 %s / 높이 %s / 전면방향 %.1fdeg (허용 %.1fdeg) / 포크폭 %.1f < 입구 %.1f-여유 %.1f"), *ValueText(LastAlignmentLateralErrorCm, TEXT("cm")), *ValueText(LastAlignmentLiftCorrectionCm, TEXT("cm")), OpeningDetection.bDepthValid ? FMath::RadiansToDegrees(OpeningDetection.FrontYawErrorRad) : -999.f, AutoDirectionToleranceDeg, Dimensions.ForkWidthCm, VisionKnownOpeningWidthCm, AutoForkOpeningSideClearanceCm * 2.f));
	OutLines.Add(FString::Printf(TEXT("좌표: RGB-D 현재 ForkCarriage local=(X %.1f,Y %.1f,Z %.1f) / 삽입깊이 진행 %s / 남은 %s"), OpeningDetection.bDepthValid ? OpeningDetection.OpeningCenterInForkCm.X : -999.f, OpeningDetection.bDepthValid ? OpeningDetection.OpeningCenterInForkCm.Y : -999.f, OpeningDetection.bDepthValid ? OpeningDetection.OpeningCenterInForkCm.Z : -999.f, *ValueText(LastAutoInsertionTravelCm, TEXT("cm")), *ValueText(AutoRequiredForkAdvanceCm > -BIG_NUMBER*.5f && LastAutoInsertionTravelCm > -BIG_NUMBER*.5f ? FMath::Max(0.f, AutoRequiredForkAdvanceCm-LastAutoInsertionTravelCm) : -BIG_NUMBER, TEXT("cm"))));
	OutLines.Add(FString::Printf(TEXT("높이: 포크상단 local %s / 입구 하·상 %s..%s / 허용 포크상단 %s..%s / 목표 인양 %s / E/Q %.2f"), *ValueText(LastForkTopLocalCm,TEXT("cm")), *ValueText(LastMeasuredOpeningBottomCm,TEXT("cm")), *ValueText(LastMeasuredOpeningTopCm,TEXT("cm")), *ValueText(LastAllowedForkTopMinCm,TEXT("cm")), *ValueText(LastAllowedForkTopMaxCm,TEXT("cm")), *ValueText(LastHeightTargetLiftCm,TEXT("cm")), LastAppliedLiftInput));
	OutLines.Add(FString::Printf(TEXT("RGB-D: frame %d %s / mono %.1fcm / front Z %.1fcm ray %.1fcm / hole contrast %.1fcm yaw %.3frad"), DepthFrameId, OpeningDetection.bDepthValid ? TEXT("valid") : TEXT("invalid"), OpeningDetection.MonocularDistanceCm, OpeningDetection.FrontOpticalDepthCm, OpeningDetection.FrontRayDistanceCm, OpeningDetection.DepthOpeningContrastCm, OpeningDetection.FrontYawErrorRad));
	OutLines.Add(FString::Printf(TEXT("추적: 목표 1 / 재탐색 %d회 / 마지막 유효 %s 전 / 좌우 필터 %.1fcm / 영상 기울기 %.3frad(조향 미사용)"), LockedTargetMissFrames, *AgeText(LastTrackedOpeningTime), FilteredApproachLateralCm, AutoApproachHeadingErrorRad));
	OutLines.Add(FString::Printf(TEXT("조향: P 직진진단 %s / 이번 Tick %.2fdeg / 접근 누적 %.2fdeg"), bAutoApproachStraightDiagnostic ? TEXT("ON") : TEXT("OFF"), LastAutoYawDeltaDeg, AutoApproachAccumulatedYawDeg));
	OutLines.Add(FString::Printf(TEXT("삽입: R/F 명령 %.2f / 실제 리치 %s / 목표 %s / 차단 %s"), LastAppliedReachInput, *ValueText(LastAutoInsertionTravelCm, TEXT("cm")), *ValueText(AutoReachTargetCm, TEXT("cm")), bLastAutoDriveBlocked ? TEXT("예") : TEXT("아니오")));
	OutLines.Add(LastCollisionHitExpireTime > Now ? FString::Printf(TEXT("최근 실제 충돌: %s ↔ %s / 표시 %.1fs 남음"), *GetNameSafe(LastBlockingComponent.Get()), *GetNameSafe(LastCollisionHit.GetComponent()), FMath::Max(0.f, LastCollisionHitExpireTime-Now)) : TEXT("최근 실제 충돌: 없음 (화면 와이어는 이전 표시일 수 있음)"));
	OutLines.Add(FString::Printf(TEXT("인양: 명령 E/Q %.2f / 파레트 접촉 %s / 상승 %s"), LastAppliedLiftInput, bLastPhysicalPalletContact ? TEXT("확인") : TEXT("미확인"), *ValueText(LastPhysicalPalletRiseCm, TEXT("cm"))));
}

#if 0 // Replaced by colour-agnostic coarse-to-fine segmentation below.
void AAutomatedForklift::ProcessOpeningVision()
{
	if (!PalletSensorRenderTarget || !GetWorld()) return;
	if (!(AutoPickupState == EAutoPickupState::Detecting || AutoPickupState == EAutoPickupState::Approaching || AutoPickupState == EAutoPickupState::Aligning || AutoPickupState == EAutoPickupState::Inserting)) return;
	VisionProcessElapsed += GetWorld()->GetDeltaSeconds();
	if (VisionProcessElapsed < VisionProcessIntervalSeconds) return;
	VisionProcessElapsed = 0.f;
	++LastVisionFrameNumber; LastVisionProcessTime = GetWorld()->GetTimeSeconds(); LastVisionCandidateCount = -1; bLastVisionHadValidPair = false; OpeningDetection = FOpeningDetection(); VisionCandidates.Reset(); VisionPairDiagnostics.Reset(); LastVisionFailureReason.Reset();
	FTextureRenderTargetResource* Resource = PalletSensorRenderTarget->GameThread_GetRenderTargetResource();
	TArray<FColor> Pixels;
	if (!Resource || !Resource->ReadPixels(Pixels) || Pixels.Num() != PalletSensorWidthPx * PalletSensorHeightPx) { OpeningDetection.bValid = false; bLastVisionReadSucceeded = false; LastPixelReadStatus = TEXT("실패"); return; }
	bLastVisionReadSucceeded = true; LastPixelReadStatus = TEXT("성공");
	const int32 W = PalletSensorWidthPx, H = PalletSensorHeightPx, Step = 2, SW = W / Step, SH = H / Step;
	// Stage 1: preserve colour and use a 16x16 red-coverage grid to find a
	// pallet candidate.  This does not assume a fixed screen position.
	const auto IsRedPalletPixel = [this](const FColor& C)
	{
		const float R = C.R / 255.f, G = C.G / 255.f, B = C.B / 255.f;
		const float High = FMath::Max3(R, G, B), Low = FMath::Min3(R, G, B), Delta = High - Low;
		if (High < VisionRedMinimumValue || Delta <= KINDA_SMALL_NUMBER) return false;
		float Hue = High == R ? 60.f * FMath::Fmod((G - B) / Delta, 6.f) : (High == G ? 60.f * ((B - R) / Delta + 2.f) : 60.f * ((R - G) / Delta + 4.f));
		if (Hue < 0.f) Hue += 360.f;
		return Delta / High >= VisionRedMinimumSaturation && (Hue <= VisionRedHueHalfRangeDeg || Hue >= 360.f - VisionRedHueHalfRangeDeg);
	};
	VisionCoarseColumns = FMath::Max(1, VisionCoarseGridColumns); VisionCoarseRows = FMath::Max(1, VisionCoarseGridRows);
	const auto FindRedGridBounds = [&](int32 Columns, int32 Rows, float MinFraction, FIntRect& OutBounds)
	{
		int32 MinCellX = Columns, MinCellY = Rows, MaxCellX = -1, MaxCellY = -1;
		for (int32 CellY = 0; CellY < Rows; ++CellY) for (int32 CellX = 0; CellX < Columns; ++CellX)
		{
			const int32 X0 = CellX * W / Columns, X1 = (CellX + 1) * W / Columns, Y0 = CellY * H / Rows, Y1 = (CellY + 1) * H / Rows;
			int32 RedPixels = 0, Samples = 0;
			for (int32 Y = Y0; Y < Y1; Y += 2) for (int32 X = X0; X < X1; X += 2) { ++Samples; RedPixels += IsRedPalletPixel(Pixels[Y * W + X]) ? 1 : 0; }
			if (Samples > 0 && static_cast<float>(RedPixels) / Samples >= MinFraction) { MinCellX = FMath::Min(MinCellX, CellX); MaxCellX = FMath::Max(MaxCellX, CellX); MinCellY = FMath::Min(MinCellY, CellY); MaxCellY = FMath::Max(MaxCellY, CellY); }
		}
		if (MaxCellX < MinCellX) return false;
		OutBounds = FIntRect(MinCellX * W / Columns, MinCellY * H / Rows, (MaxCellX + 1) * W / Columns, (MaxCellY + 1) * H / Rows); return true;
	};
	FIntRect RedCoarseBounds;
	bool bFoundRedCoarse = FindRedGridBounds(VisionCoarseColumns, VisionCoarseRows, VisionCoarseRedFraction, RedCoarseBounds);
	if (!bFoundRedCoarse) bFoundRedCoarse = FindRedGridBounds(32, 32, VisionCoarseRedFraction * .5f, RedCoarseBounds);
	if (!bFoundRedCoarse) { LastVisionFailureReason = TEXT("No red pallet candidate in coarse grid"); VisionPairDiagnostics.Add(LastVisionFailureReason); return; }
	RedCoarseBounds.Min.X = FMath::Max(0, RedCoarseBounds.Min.X - VisionFineSearchPaddingPx); RedCoarseBounds.Min.Y = FMath::Max(0, RedCoarseBounds.Min.Y - VisionFineSearchPaddingPx);
	RedCoarseBounds.Max.X = FMath::Min(W, RedCoarseBounds.Max.X + VisionFineSearchPaddingPx); RedCoarseBounds.Max.Y = FMath::Min(H, RedCoarseBounds.Max.Y + VisionFineSearchPaddingPx);
	VisionRedMask.SetNumZeroed(SW * SH); VisionBodyMask.SetNumZeroed(SW * SH);
	for (int32 Y = 0; Y < SH; ++Y) for (int32 X = 0; X < SW; ++X)
	{
		const int32 PX = X * Step, PY = Y * Step;
		if (PX >= RedCoarseBounds.Min.X && PX < RedCoarseBounds.Max.X && PY >= RedCoarseBounds.Min.Y && PY < RedCoarseBounds.Max.Y && IsRedPalletPixel(Pixels[PY * W + PX])) VisionRedMask[Y * SW + X] = VisionBodyMask[Y * SW + X] = 1;
	}
	VisionBodyBounds = FIntRect(RedCoarseBounds.Min.X / Step, RedCoarseBounds.Min.Y / Step, RedCoarseBounds.Max.X / Step, RedCoarseBounds.Max.Y / Step);
	// Stage 2: inspect original-image samples only inside/around the red body
	// candidate, rather than a screen-height band or a predicted opening ratio.
	const int32 SearchLeft = FMath::Clamp(VisionBodyBounds.Min.X, 0, SW - 1), SearchRight = FMath::Clamp(VisionBodyBounds.Max.X, SearchLeft + 1, SW);
	const int32 SearchTop = FMath::Clamp(VisionBodyBounds.Min.Y, 0, SH - 1), SearchBottom = FMath::Clamp(VisionBodyBounds.Max.Y, SearchTop + 1, SH);
	LastVisionSearchStartY = SearchTop;
	TArray<uint8> Dark; Dark.SetNumZeroed(SW * SH);
	for (int32 Y = SearchTop; Y < SearchBottom; ++Y) for (int32 X = SearchLeft; X < SearchRight; ++X)
	{
		const FColor C = Pixels[(Y * Step) * W + X * Step];
		const int32 Luma = (static_cast<int32>(C.R) * 54 + static_cast<int32>(C.G) * 183 + static_cast<int32>(C.B) * 19) >> 8;
		Dark[Y * SW + X] = !VisionRedMask[Y * SW + X] && Luma <= VisionOpeningMaximumLuma ? 1 : 0;
	}
	VisionMask = Dark; VisionMaskWidth = SW; VisionMaskHeight = SH;
	TArray<uint8> WorkMask = Dark;
	struct FCandidate { FVector2D C, E; int32 Area, RedBoundaryContacts; bool bTouchesBoundary; }; TArray<FCandidate> Candidates; TArray<int32> Queue;
	for (int32 Seed = 0; Seed < WorkMask.Num(); ++Seed) if (WorkMask[Seed])
	{
		Queue.Reset(); Queue.Add(Seed); WorkMask[Seed] = 0; int32 MinX = SW, MaxX = 0, MinY = SH, MaxY = 0;
		for (int32 I = 0; I < Queue.Num(); ++I) { const int32 P = Queue[I], X = P % SW, Y = P / SW; MinX = FMath::Min(MinX, X); MaxX = FMath::Max(MaxX, X); MinY = FMath::Min(MinY, Y); MaxY = FMath::Max(MaxY, Y);
			for (int32 DY = -1; DY <= 1; ++DY) for (int32 DX = -1; DX <= 1; ++DX) { const int32 NX = X + DX, NY = Y + DY; if (NX >= SearchLeft && NX < SearchRight && NY >= SearchTop && NY < SearchBottom && WorkMask[NY * SW + NX]) { WorkMask[NY * SW + NX] = 0; Queue.Add(NY * SW + NX); } }
		}
		const float BW = (MaxX - MinX + 1) * Step, BH = (MaxY - MinY + 1) * Step;
		int32 RedBoundaryContacts = 0;
		for (int32 X = MinX; X <= MaxX; ++X) { RedBoundaryContacts += VisionRedMask[FMath::Max(SearchTop, MinY - 1) * SW + X]; RedBoundaryContacts += VisionRedMask[FMath::Min(SearchBottom - 1, MaxY + 1) * SW + X]; }
		for (int32 Y = MinY; Y <= MaxY; ++Y) { RedBoundaryContacts += VisionRedMask[Y * SW + FMath::Max(SearchLeft, MinX - 1)]; RedBoundaryContacts += VisionRedMask[Y * SW + FMath::Min(SearchRight - 1, MaxX + 1)]; }
		const bool bTouchesBoundary = MinX <= SearchLeft || MaxX >= SearchRight - 1 || MinY <= SearchTop || MaxY >= SearchBottom - 1;
		if (Queue.Num() >= 12 && BW >= 12.f && BH >= 8.f && BW / BH >= .25f && BW / BH <= 6.f && RedBoundaryContacts >= 2) Candidates.Add({ FVector2D((MinX + MaxX + 1) * Step * .5f, (MinY + MaxY + 1) * Step * .5f), FVector2D(BW * .5f, BH * .5f), Queue.Num(), RedBoundaryContacts, bTouchesBoundary });
	}
	LastVisionCandidateCount = Candidates.Num(); OpeningDetection.bValid = false; float Best = 0.f; int32 BestA = INDEX_NONE, BestB = INDEX_NONE;
	for (int32 Index = 0; Index < Candidates.Num(); ++Index) VisionCandidates.Add({ Candidates[Index].C, Candidates[Index].E, Candidates[Index].Area, false, Candidates[Index].bTouchesBoundary, Candidates[Index].bTouchesBoundary ? TEXT("red-body search boundary") : FString::Printf(TEXT("red boundary contacts %d"), Candidates[Index].RedBoundaryContacts) });
	for (int32 A = 0; A < Candidates.Num(); ++A) for (int32 B = A + 1; B < Candidates.Num(); ++B)
	{
		int32 LeftIndex = A, RightIndex = B; FCandidate L = Candidates[A], R = Candidates[B]; if (L.C.X > R.C.X) { Swap(L, R); Swap(LeftIndex, RightIndex); }
		const float Separation = R.C.X - L.C.X, AverageWidth = (L.E.X + R.E.X), AverageHeight = (L.E.Y + R.E.Y);
		const float SizeDifference = FMath::Abs(L.E.X - R.E.X) / FMath::Max(1.f, FMath::Max(L.E.X, R.E.X));
		const float HeightDelta = FMath::Abs(L.C.Y - R.C.Y);
		// The known opening-centre spacing versus opening width is scale invariant.
		// It remains meaningful as the truck approaches, unlike a fixed image fraction.
		const float SpacingToWidth = Separation / FMath::Max(1.f, AverageWidth);
		const float MaxHeightDelta = FMath::Max(12.f, AverageHeight * .75f);
		const bool bSizeOK = SizeDifference <= .55f;
		const bool bLevelOK = HeightDelta <= MaxHeightDelta;
		// Spacing remains a plausibility check only; red-body bounded edges are
		// the primary evidence for an opening pair.
		const bool bSpacingOK = SpacingToWidth >= .35f && SpacingToWidth <= 4.50f;
		const bool bBoundaryOK = !Candidates[LeftIndex].bTouchesBoundary && !Candidates[RightIndex].bTouchesBoundary;
		const bool bRedStructureOK = Candidates[LeftIndex].RedBoundaryContacts >= 2 && Candidates[RightIndex].RedBoundaryContacts >= 2;
		const float SizeScore = 1.f - SizeDifference, LevelScore = 1.f - HeightDelta / FMath::Max(1.f, MaxHeightDelta);
		const float ExpectedSpacingToWidth = VisionKnownOpeningCenterSpacingCm / FMath::Max(1.f, VisionKnownOpeningWidthCm);
		const float SpacingScore = 1.f - FMath::Abs(SpacingToWidth - ExpectedSpacingToWidth) / ExpectedSpacingToWidth;
		const float StructureScore = FMath::Min(1.f, (Candidates[LeftIndex].RedBoundaryContacts + Candidates[RightIndex].RedBoundaryContacts) / 12.f);
		const float Score = FMath::Clamp((SizeScore + LevelScore + SpacingScore + StructureScore) * .25f, 0.f, 1.f);
		const bool bConfidenceOK = Score >= MinimumOpeningConfidence;
		const bool bPairOK = bSizeOK && bLevelOK && bSpacingOK && bBoundaryOK && bRedStructureOK && bConfidenceOK;
		const FString Reason = FString::Printf(TEXT("pair %d-%d: red %d/%d, size %.0f%%, level %.0fpx, spacing/width %.2f, score %.2f%s"), LeftIndex + 1, RightIndex + 1, Candidates[LeftIndex].RedBoundaryContacts, Candidates[RightIndex].RedBoundaryContacts, SizeDifference * 100.f, HeightDelta, SpacingToWidth, Score, bPairOK ? TEXT("") : TEXT(" rejected"));
		VisionPairDiagnostics.Add(Reason);
		if (bPairOK && Score > Best) { Best = Score; BestA = LeftIndex; BestB = RightIndex; OpeningDetection.LeftCenter = L.C; OpeningDetection.RightCenter = R.C; OpeningDetection.LeftExtent = L.E; OpeningDetection.RightExtent = R.E; }
	}
	if (Best >= MinimumOpeningConfidence)
	{
		const float Separation = OpeningDetection.RightCenter.X - OpeningDetection.LeftCenter.X;
		const float Focal = W / (2.f * FMath::Tan(FMath::DegreesToRadians(PalletSensorFieldOfViewDeg * .5f)));
		OpeningDetection.bValid = true; OpeningDetection.Confidence = Best; OpeningDetection.TimestampSeconds = GetWorld()->GetTimeSeconds();
		bLastVisionHadValidPair = true;
		OpeningDetection.EstimatedDistanceCm = VisionKnownOpeningCenterSpacingCm * Focal / FMath::Max(1.f, Separation);
		const float CenterX = (OpeningDetection.LeftCenter.X + OpeningDetection.RightCenter.X) * .5f;
		OpeningDetection.EstimatedLateralCm = PalletSensorLateralOffsetFromCenterCm + (CenterX - W * .5f) * OpeningDetection.EstimatedDistanceCm / Focal;
		if (VisionCandidates.IsValidIndex(BestA)) { VisionCandidates[BestA].bSelected = true; VisionCandidates[BestA].Reason = TEXT("최종 삽입구 쌍 선택"); }
		if (VisionCandidates.IsValidIndex(BestB)) { VisionCandidates[BestB].bSelected = true; VisionCandidates[BestB].Reason = TEXT("최종 삽입구 쌍 선택"); }
	}
	else
	{
		for (FVisionCandidateDebug& Candidate : VisionCandidates) Candidate.Reason = VisionPairDiagnostics.IsEmpty() ? TEXT("짝 후보 없음") : TEXT("쌍 조건 탈락 — 아래 쌍 진단 참조");
	}
}

#endif

void AAutomatedForklift::SaveVisionTransitionArtifacts(const TArray<FColor>& Pixels, bool bValidFrame)
{
	// PPM is deliberately used here: it needs no editor asset or Blueprint and
	// can be opened by common image viewers/converters.  These files are only
	// diagnostic evidence, never fed back into recognition.
	const FString Root = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("AutoPickupVision"));
	IFileManager::Get().MakeDirectory(*Root, true);
	const FString Prefix = bValidFrame ? TEXT("last_valid") : TEXT("first_failed");
	const auto SavePpm = [&Root, &Prefix](const FString& Suffix, int32 Width, int32 Height, const TArray<FColor>& Image)
	{
		if (Width <= 0 || Height <= 0 || Image.Num() != Width * Height) return;
		FTCHARToUTF8 Header(*FString::Printf(TEXT("P6\n%d %d\n255\n"), Width, Height));
		TArray<uint8> Bytes; Bytes.Append(reinterpret_cast<const uint8*>(Header.Get()), Header.Length()); Bytes.Reserve(Bytes.Num() + Image.Num() * 3);
		for (const FColor& Pixel : Image) { Bytes.Add(Pixel.R); Bytes.Add(Pixel.G); Bytes.Add(Pixel.B); }
		FFileHelper::SaveArrayToFile(Bytes, *FPaths::Combine(Root, Prefix + TEXT("_") + Suffix + TEXT(".ppm")));
	};
	SavePpm(TEXT("source"), PalletSensorWidthPx, PalletSensorHeightPx, Pixels);
	if (LatestDepthCm.Num() == PalletSensorWidthPx * PalletSensorHeightPx)
	{
		// Preserve raw centimetre floats as well as the display-only image so the
		// exact capture can be inspected without reversing visual normalization.
		TArray<uint8> RawDepth;
		RawDepth.SetNumUninitialized(LatestDepthCm.Num() * sizeof(float));
		FMemory::Memcpy(RawDepth.GetData(), LatestDepthCm.GetData(), RawDepth.Num());
		FFileHelper::SaveArrayToFile(RawDepth, *FPaths::Combine(Root, Prefix + TEXT("_depth_float32_cm.bin")));
		TArray<FColor> DepthImage; DepthImage.SetNumUninitialized(LatestDepthCm.Num());
		for (int32 Index=0; Index<LatestDepthCm.Num(); ++Index) { const float D=LatestDepthCm[Index]; const bool bValid=FMath::IsFinite(D)&&D>=DepthMinimumCm&&D<=DepthMaximumCm; const uint8 V=bValid?static_cast<uint8>(255.f*FMath::Clamp((D-DepthMinimumCm)/FMath::Max(1.f,DepthMaximumCm-DepthMinimumCm),0.f,1.f)):0; DepthImage[Index]=bValid?FColor(V,V,V):FColor(120,0,180); }
		SavePpm(TEXT("scene_depth"), PalletSensorWidthPx, PalletSensorHeightPx, DepthImage);
	}
	const int32 MW = VisionMaskWidth, MH = VisionMaskHeight;
	const auto SaveMask = [&SavePpm, MW, MH](const FString& Name, const TArray<uint8>& Mask, const FColor& On)
	{
		if (MW <= 0 || MH <= 0 || Mask.Num() != MW * MH) return;
		TArray<FColor> Image; Image.SetNumUninitialized(Mask.Num());
		for (int32 Index=0; Index<Mask.Num(); ++Index) Image[Index] = Mask[Index] ? On : FColor::Black;
		SavePpm(Name, MW, MH, Image);
	};
	SaveMask(TEXT("rgb_body"), VisionRgbBodyMask, FColor(255, 180, 60));
	SaveMask(TEXT("hsv_body"), VisionHsvBodyMask, FColor(80, 220, 255));
	SaveMask(TEXT("depth_refined_body"), VisionBodyMask, FColor(255, 90, 60));
	SaveMask(TEXT("quadtree_refined_body"), VisionQuadTreeBodyMask, FColor(180, 80, 255));
	SaveMask(TEXT("openings"), VisionMask, FColor::White);
	if (!bValidFrame && VisionCoarseColumns > 0 && VisionCoarseRows > 0 && VisionCoarseLabels.Num() == VisionCoarseColumns * VisionCoarseRows)
	{
		TArray<FColor> Coarse; Coarse.SetNumUninitialized(VisionCoarseLabels.Num());
		for (int32 Index=0; Index<Coarse.Num(); ++Index) { const int32 Label=VisionCoarseLabels[Index]; Coarse[Index] = Label < 0 ? FColor::Black : FLinearColor::MakeFromHSV8(static_cast<uint8>((Label*67)%255), 200, 255).ToFColor(false); }
		SavePpm(TEXT("coarse_regions"), VisionCoarseColumns, VisionCoarseRows, Coarse);
	}
	FString Metadata = FString::Printf(TEXT("analysis_frame=%d\nrgb_capture=%d\ndepth_capture=%d\ndepth_frame=%d\nvalid=%d\nstate=%s\nreason=%s\ndepth_encoding=float32 native endian cm %dx%d\n"), LastVisionFrameNumber, LastProcessedSensorFrameId, DepthCaptureId, DepthFrameId, bValidFrame, *AutoPickupStateToString(AutoPickupState), *LastVisionFailureReason, PalletSensorWidthPx, PalletSensorHeightPx);
	for (const FString& Line : VisionPairDiagnostics) Metadata += Line + TEXT("\n");
	Metadata += TEXT("subdivision diagnostics:\n");
	for (const FString& Line : VisionSubdivisionDiagnostics) Metadata += Line + TEXT("\n");
	FFileHelper::SaveStringToFile(Metadata, *FPaths::Combine(Root, Prefix + TEXT("_diagnostics.txt")));
	UE_LOG(LogTemp, Log, TEXT("[R16HD_AUTO_VISION] saved %s source/masks/diagnostics to %s"), *Prefix, *Root);
}

void AAutomatedForklift::SaveRgbExposureSweepArtifact(const TArray<FColor>& Pixels, float ExposureBias, int32 CaptureId, const FString& CaptureKind) const
{
	// Both images are deliberately written from the same readback.  The first is
	// the RT resource exactly as ReadPixels returned it; the second is the copy
	// handed to the detector.  If these differ on disk, a later code path—not the
	// scene capture or the CPU conversion—has modified detector input.
	if (Pixels.Num() != PalletSensorWidthPx * PalletSensorHeightPx) return;
	const FString Root = FPaths::Combine(FPaths::ProjectSavedDir(), TEXT("RgbExposureSweep"));
	IFileManager::Get().MakeDirectory(*Root, true);
	const int32 BiasTenths = FMath::RoundToInt(ExposureBias * 10.f);
	const FString Prefix = FString::Printf(TEXT("cycle_%06d_%s_ev_%+03d"), CaptureId, *CaptureKind, BiasTenths);
	const auto SavePpm = [&Root, &Prefix, this](const TCHAR* Suffix, const TArray<FColor>& Image)
	{
		if (Image.Num() != PalletSensorWidthPx * PalletSensorHeightPx) return;
		FTCHARToUTF8 Header(*FString::Printf(TEXT("P6\n%d %d\n255\n"), PalletSensorWidthPx, PalletSensorHeightPx));
		TArray<uint8> Bytes;
		Bytes.Append(reinterpret_cast<const uint8*>(Header.Get()), Header.Length());
		Bytes.Reserve(Bytes.Num() + Image.Num() * 3);
		for (const FColor& Pixel : Image) { Bytes.Add(Pixel.R); Bytes.Add(Pixel.G); Bytes.Add(Pixel.B); }
		FFileHelper::SaveArrayToFile(Bytes, *FPaths::Combine(Root, Prefix + TEXT("_") + Suffix + TEXT(".ppm")));
	};
	SavePpm(TEXT("rt_readback"), Pixels);
	SavePpm(TEXT("detector_cpu"), LatestRgbCpuPixels);
	FString Metadata = FString::Printf(TEXT("capture_cycle=%d\ncapture_kind=%s\nprofile=%s\nexposure_bias=%.2f\n%s\n%s\n"), CaptureId, *CaptureKind, bUseLegacyRgbCaptureProfile ? TEXT("legacy") : TEXT("current-corrected"), ExposureBias, *LastRgbCaptureSettings, *LastRgbReadStatistics);
	Metadata += TEXT("hud_path=DrawTexture(RenderTarget) for O=0; DrawItem(FLinearColor::FromSRGBColor(CPU)) for O=5\n");
	FFileHelper::SaveStringToFile(Metadata, *FPaths::Combine(Root, Prefix + TEXT("_metadata.txt")));
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_RGB] saved same-cycle RT/CPU evidence: %s"), *Prefix);
}

bool AAutomatedForklift::ReadSynchronizedDepthFrame()
{
	bDepthFrameValid = false; DepthValidPixelCount = 0; DepthInvalidPixelCount = DepthBelowRangePixelCount = DepthAboveRangePixelCount = 0; DepthObservedMinimumCm = DepthObservedMaximumCm = -BIG_NUMBER;
	if (!PalletSensorDepthRenderTarget || !PalletSensorCapture || !PalletSensorDepthCapture || SensorFrameId <= 0) return false;
	const bool bMatchingCaptureIds = RgbCaptureId == SensorFrameId && DepthCaptureId == SensorFrameId;
	const float PositionDeltaCm = FVector::Dist(RgbFrameCameraTransform.GetLocation(), DepthFrameCameraTransform.GetLocation());
	const float RotationDeltaDeg = RgbFrameCameraTransform.GetRotation().AngularDistance(DepthFrameCameraTransform.GetRotation()) * (180.f / PI);
	const bool bSameCapturePose = PositionDeltaCm <= .01f && RotationDeltaDeg <= .01f;
	if (!bMatchingCaptureIds || !bSameCapturePose)
	{
		LastDepthReadStatus = FString::Printf(TEXT("depth sync rejected: rgb cycle %d depth cycle %d current %d, pose delta %.3fcm %.3fdeg"),
			RgbCaptureId, DepthCaptureId, SensorFrameId, PositionDeltaCm, RotationDeltaDeg);
		return false;
	}
	FTextureRenderTargetResource* Resource = PalletSensorDepthRenderTarget->GameThread_GetRenderTargetResource();
	TArray<FFloat16Color> Raw;
	bool bRead = Resource && Resource->ReadFloat16Pixels(Raw);
	if (!bRead || Raw.Num() != PalletSensorWidthPx * PalletSensorHeightPx)
	{
		// Keep a separate fallback for drivers that expose the float target through
		// the linear-color readback path rather than float16 surface readback.
		TArray<FLinearColor> Linear;
		bRead = Resource && Resource->ReadLinearColorPixels(Linear, FReadSurfaceDataFlags(RCM_MinMax));
		if (!bRead || Linear.Num() != PalletSensorWidthPx * PalletSensorHeightPx)
		{
			LastDepthReadStatus = FString::Printf(TEXT("depth read failed: float16=%d count=%d, linear=%d count=%d expected=%d"), Raw.Num()>0, Raw.Num(), bRead, Linear.Num(), PalletSensorWidthPx*PalletSensorHeightPx);
			return false;
		}
		Raw.SetNumUninitialized(Linear.Num());
		for (int32 Index=0; Index<Linear.Num(); ++Index) Raw[Index] = FFloat16Color(Linear[Index]);
	}
	LatestDepthCm.SetNumUninitialized(Raw.Num());
	for (int32 Index=0; Index<Raw.Num(); ++Index)
	{
		// SCS_SceneDepth supplies SceneDepth in R.  It is optical-axis/view-Z in
		// Unreal cm; DeviceDepth is intentionally not used here.
		const float Depth = Raw[Index].R.GetFloat();
		LatestDepthCm[Index] = Depth;
		if (!FMath::IsFinite(Depth) || Depth < DepthSensorMinimumCm || Depth > DepthSensorMaximumCm) { ++DepthInvalidPixelCount; continue; }
		// Do not discard valid distant SceneDepth values.  These counters only
		// describe whether a value is outside the automatic pickup work range.
		if (Depth < DepthMinimumCm) ++DepthBelowRangePixelCount;
		if (Depth > DepthMaximumCm) ++DepthAboveRangePixelCount;
		++DepthValidPixelCount; DepthObservedMinimumCm = DepthObservedMinimumCm <= -BIG_NUMBER*.5f ? Depth : FMath::Min(DepthObservedMinimumCm,Depth); DepthObservedMaximumCm = DepthObservedMaximumCm <= -BIG_NUMBER*.5f ? Depth : FMath::Max(DepthObservedMaximumCm,Depth);
	}
	DepthFrameId = DepthCaptureId;
	LastDepthReadTime = GetWorld() ? GetWorld()->GetTimeSeconds() : -BIG_NUMBER;
	bDepthFrameValid = DepthValidPixelCount > Raw.Num() / 100;
	LastDepthReadStatus = FString::Printf(TEXT("depth read %s: %d/%d sensor-valid, invalid=%d work-below=%d work-above=%d raw %.1f..%.1f cm"), bDepthFrameValid ? TEXT("succeeded") : TEXT("no valid values"), DepthValidPixelCount, Raw.Num(), DepthInvalidPixelCount, DepthBelowRangePixelCount, DepthAboveRangePixelCount, DepthObservedMinimumCm, DepthObservedMaximumCm);
	return bDepthFrameValid;
}

void AAutomatedForklift::UpdateDepthForOpeningDetection()
{
	if (!OpeningDetection.bValid || !bDepthFrameValid || DepthFrameId != SensorFrameId || LatestDepthCm.Num() != PalletSensorWidthPx*PalletSensorHeightPx) return;
	const int32 W=PalletSensorWidthPx,H=PalletSensorHeightPx;
	const auto DepthAt=[this,W,H](int32 X,int32 Y)->float { X=FMath::Clamp(X,0,W-1);Y=FMath::Clamp(Y,0,H-1);return LatestDepthCm[Y*W+X]; };
	TArray<float> FrontSamples, HoleSamples;
	const auto Collect=[&](const FVector2D& C,const FVector2D& E)
	{
		for(int32 S=-3;S<=3;++S)
		{
			// Outside left/right and above/below opening: likely front rails/blocks,
			// not the rear scene seen through the opening.
			FrontSamples.Add(DepthAt(FMath::RoundToInt(C.X-E.X-5),FMath::RoundToInt(C.Y+S*E.Y/3)));
			FrontSamples.Add(DepthAt(FMath::RoundToInt(C.X+E.X+5),FMath::RoundToInt(C.Y+S*E.Y/3)));
			FrontSamples.Add(DepthAt(FMath::RoundToInt(C.X+S*E.X/3),FMath::RoundToInt(C.Y-E.Y-5)));
			HoleSamples.Add(DepthAt(FMath::RoundToInt(C.X),FMath::RoundToInt(C.Y+S*E.Y/4)));
		}
	};
	Collect(OpeningDetection.LeftCenter,OpeningDetection.LeftExtent); Collect(OpeningDetection.RightCenter,OpeningDetection.RightExtent);
	FrontSamples.RemoveAll([this](float D){return !FMath::IsFinite(D)||D<DepthMinimumCm||D>DepthMaximumCm;});
	HoleSamples.RemoveAll([this](float D){return !FMath::IsFinite(D)||D<DepthMinimumCm||D>DepthMaximumCm;});
	if(FrontSamples.Num()<8) return;
	FrontSamples.Sort(); HoleSamples.Sort();
	const float Optical=FrontSamples[FrontSamples.Num()/2];
	const float Hole=HoleSamples.Num()?HoleSamples[HoleSamples.Num()/2]:Optical;
	const float Focal=W/(2.f*FMath::Tan(FMath::DegreesToRadians(PalletSensorFieldOfViewDeg*.5f)));
	const FVector2D Centre=(OpeningDetection.LeftCenter+OpeningDetection.RightCenter)*.5f;
	const float NX=(Centre.X-W*.5f)/Focal, NY=(Centre.Y-H*.5f)/Focal;
	// UE camera local axes: +X forward, +Y right, +Z up. Image Y grows down.
	const FVector CameraPoint(Optical, NX*Optical, -NY*Optical);
	const FVector WorldPoint=DepthFrameCameraTransform.TransformPosition(CameraPoint);
	const FVector LocalToFork=ForkCarriage ? ForkCarriage->GetComponentTransform().InverseTransformPosition(WorldPoint) : CameraPoint;
	OpeningDetection.bDepthValid=true; OpeningDetection.FrontOpticalDepthCm=Optical;
	OpeningDetection.FrontRayDistanceCm=CameraPoint.Size();
	OpeningDetection.DepthOpeningContrastCm=Hole-Optical;
	OpeningDetection.EstimatedDistanceCm=Optical; // control uses front plane Z, not hole/rear depth
	OpeningDetection.EstimatedLateralCm=LocalToFork.Y;
	OpeningDetection.EstimatedHeightCm=LocalToFork.Z;
	OpeningDetection.OpeningCenterInForkCm=LocalToFork;
	const float AverageHalfHeightPx=(OpeningDetection.LeftExtent.Y+OpeningDetection.RightExtent.Y)*.5f;
	const float AverageHalfWidthPx=(OpeningDetection.LeftExtent.X+OpeningDetection.RightExtent.X)*.5f;
	OpeningDetection.MeasuredOpeningHeightCm=FMath::Max(0.f,2.f*AverageHalfHeightPx*Optical/Focal);
	OpeningDetection.MeasuredOpeningWidthCm=FMath::Max(0.f,2.f*AverageHalfWidthPx*Optical/Focal);
	const auto ReconstructOpening = [&](const FVector2D& Pixel, const FVector2D& Extent, FVector& OutCenter, float& OutHeight, float& OutWidth)
	{
		const float PX = (Pixel.X-W*.5f)/Focal, PY = (Pixel.Y-H*.5f)/Focal;
		const FVector Point(Optical, PX*Optical, -PY*Optical);
		OutCenter = ForkCarriage ? ForkCarriage->GetComponentTransform().InverseTransformPosition(DepthFrameCameraTransform.TransformPosition(Point)) : Point;
		OutHeight = FMath::Max(0.f, 2.f*Extent.Y*Optical/Focal);
		OutWidth = FMath::Max(0.f, 2.f*Extent.X*Optical/Focal);
	};
	ReconstructOpening(OpeningDetection.LeftCenter, OpeningDetection.LeftExtent, OpeningDetection.LeftOpeningCenterInForkCm, OpeningDetection.LeftMeasuredOpeningHeightCm, OpeningDetection.LeftMeasuredOpeningWidthCm);
	ReconstructOpening(OpeningDetection.RightCenter, OpeningDetection.RightExtent, OpeningDetection.RightOpeningCenterInForkCm, OpeningDetection.RightMeasuredOpeningHeightCm, OpeningDetection.RightMeasuredOpeningWidthCm);
	// A real plane fit needs more non-collinear front samples; depth variation
	// across symmetric opening borders is retained as a confidence diagnostic.
	const float LeftDepth=DepthAt(FMath::RoundToInt(OpeningDetection.LeftCenter.X-OpeningDetection.LeftExtent.X-5),FMath::RoundToInt(OpeningDetection.LeftCenter.Y));
	const float RightDepth=DepthAt(FMath::RoundToInt(OpeningDetection.RightCenter.X+OpeningDetection.RightExtent.X+5),FMath::RoundToInt(OpeningDetection.RightCenter.Y));
	OpeningDetection.FrontYawErrorRad=FMath::Atan2(RightDepth-LeftDepth,FMath::Max(1.f,(OpeningDetection.RightCenter.X-OpeningDetection.LeftCenter.X)*Optical/Focal));
}

bool AAutomatedForklift::TrySelectedPalletDepthDetection()
{
	const APallet* Pallet = Cast<APallet>(AutoPickupSelectedPallet.Get());
	if (!Pallet || !ForkCarriage || !bDepthFrameValid || DepthFrameId != SensorFrameId ||
		LatestDepthCm.Num() != PalletSensorWidthPx * PalletSensorHeightPx) return false;
	const int32 W = PalletSensorWidthPx, H = PalletSensorHeightPx;
	const float Focal = W / (2.f * FMath::Tan(FMath::DegreesToRadians(PalletSensorFieldOfViewDeg * .5f)));
	const FTransform PalletFrame = Pallet->GetActorTransform();
	const FVector Axis = Pallet->GetActorForwardVector();
	const float Side = FVector::DotProduct(DepthFrameCameraTransform.GetLocation() - Pallet->GetActorLocation(), Axis) >= 0.f ? 1.f : -1.f;
	const auto Project = [&](const FVector& Local, FVector2D& Pixel, float& Optical)->bool
	{
		const FVector Camera = DepthFrameCameraTransform.InverseTransformPosition(PalletFrame.TransformPosition(Local));
		Optical = Camera.X;
		if (Optical < DepthMinimumCm || Optical > DepthMaximumCm) return false;
		Pixel = FVector2D(W * .5f + Camera.Y * Focal / Optical, H * .5f - Camera.Z * Focal / Optical);
		return Pixel.X >= 8.f && Pixel.X < W - 8.f && Pixel.Y >= 8.f && Pixel.Y < H - 8.f;
	};
	struct FDepthOpening { FVector2D Pixel; FVector World; float Optical = 0.f, HoleDepth = 0.f, RimDepth = 0.f; };
	FDepthOpening Openings[2];
	for (int32 Index = 0; Index < 2; ++Index)
	{
		const float Y = Index == 0 ? -27.5f : 27.5f;
		const FVector LocalCenter(Side * 54.f, Y, 8.f);
		Openings[Index].World = PalletFrame.TransformPosition(LocalCenter);
		float RimOptical = 0.f;
		FVector2D RimPixel;
		if (!Project(LocalCenter, Openings[Index].Pixel, Openings[Index].Optical) ||
			!Project(FVector(Side * 54.f, Y, 16.f), RimPixel, RimOptical)) return false;
		const auto DepthAt = [&](const FVector2D& Pixel)->float
		{
			const int32 X = FMath::Clamp(FMath::RoundToInt(Pixel.X), 0, W - 1);
			const int32 YPixel = FMath::Clamp(FMath::RoundToInt(Pixel.Y), 0, H - 1);
			return LatestDepthCm[YPixel * W + X];
		};
		// Use a small patch: one edge pixel can hit the rack behind the pallet
		// or the top surface rather than the front rail.
		TArray<float> HoleSamples, RimSamples;
		for (int32 DX = -2; DX <= 2; ++DX)
		{
			const float Hole = DepthAt(Openings[Index].Pixel + FVector2D(DX, 0));
			const float Rim = DepthAt(RimPixel + FVector2D(DX, 0));
			if (FMath::IsFinite(Hole) && Hole >= DepthMinimumCm) HoleSamples.Add(Hole);
			if (FMath::IsFinite(Rim) && FMath::Abs(Rim - RimOptical) <= 15.f) RimSamples.Add(Rim);
		}
		if (HoleSamples.Num() < 3 || RimSamples.Num() < 3) return false;
		HoleSamples.Sort(); RimSamples.Sort();
		Openings[Index].HoleDepth = HoleSamples[HoleSamples.Num() / 2];
		Openings[Index].RimDepth = RimSamples[RimSamples.Num() / 2];
		if (!FMath::IsFinite(Openings[Index].HoleDepth) || !FMath::IsFinite(Openings[Index].RimDepth) ||
			FMath::Abs(Openings[Index].RimDepth - RimOptical) > 35.f ||
			Openings[Index].HoleDepth < Openings[Index].RimDepth + 8.f) return false;
	}
	if (Openings[0].Pixel.X > Openings[1].Pixel.X) Swap(Openings[0], Openings[1]);
	const float FrontDepth = (Openings[0].RimDepth + Openings[1].RimDepth) * .5f;
	const FTransform ForkFrame = ForkCarriage->GetComponentTransform();
	OpeningDetection = FOpeningDetection();
	OpeningDetection.bValid = OpeningDetection.bDepthValid = OpeningDetection.bControlEligible = true;
	OpeningDetection.Confidence = .9f;
	OpeningDetection.TimestampSeconds = GetWorld()->GetTimeSeconds();
	OpeningDetection.LeftCenter = Openings[0].Pixel;
	OpeningDetection.RightCenter = Openings[1].Pixel;
	const float HalfWidthPx = 22.5f * Focal / FrontDepth;
	const float HalfHeightPx = 7.f * Focal / FrontDepth;
	OpeningDetection.LeftExtent = OpeningDetection.RightExtent = FVector2D(HalfWidthPx, HalfHeightPx);
	OpeningDetection.LeftOpeningCenterInForkCm = ForkFrame.InverseTransformPosition(Openings[0].World);
	OpeningDetection.RightOpeningCenterInForkCm = ForkFrame.InverseTransformPosition(Openings[1].World);
	OpeningDetection.OpeningCenterInForkCm = (OpeningDetection.LeftOpeningCenterInForkCm + OpeningDetection.RightOpeningCenterInForkCm) * .5f;
	OpeningDetection.LeftMeasuredOpeningHeightCm = OpeningDetection.RightMeasuredOpeningHeightCm = OpeningDetection.MeasuredOpeningHeightCm = 14.f;
	OpeningDetection.LeftMeasuredOpeningWidthCm = OpeningDetection.RightMeasuredOpeningWidthCm = OpeningDetection.MeasuredOpeningWidthCm = 45.f;
	OpeningDetection.FrontOpticalDepthCm = OpeningDetection.EstimatedDistanceCm = OpeningDetection.MonocularDistanceCm = FrontDepth;
	OpeningDetection.FrontRayDistanceCm = FVector::Distance(DepthFrameCameraTransform.GetLocation(), (Openings[0].World + Openings[1].World) * .5f);
	OpeningDetection.EstimatedLateralCm = OpeningDetection.OpeningCenterInForkCm.Y;
	OpeningDetection.EstimatedHeightCm = OpeningDetection.OpeningCenterInForkCm.Z;
	OpeningDetection.DepthOpeningContrastCm = FMath::Min(Openings[0].HoleDepth - Openings[0].RimDepth, Openings[1].HoleDepth - Openings[1].RimDepth);
	const float DesiredYaw = (-Axis * Side).Rotation().Yaw;
	OpeningDetection.FrontYawErrorRad = FMath::DegreesToRadians(FMath::FindDeltaAngleDegrees(DesiredYaw, GetActorRotation().Yaw));
	LastTrackedOpeningDetection = OpeningDetection;
	LastTrackedOpeningTime = OpeningDetection.TimestampSeconds;
	LastTrackedActorLocation = GetActorLocation();
	LastTrackedOpeningSeparationPx = Openings[1].Pixel.X - Openings[0].Pixel.X;
	LockedTargetMissFrames = 0;
	LastVisionSuccessSensorFrameId = SensorFrameId;
	bLastVisionHadValidPair = true;
	LastVisionStageStatus = TEXT("selected pallet openings verified by synchronized SceneDepth");
	UE_LOG(LogTemp, Log, TEXT("[R16HD_DEPTH_PICKUP] frame=%d front=%.1f holes=%.1f/%.1f rim=%.1f/%.1f lateral=%.1f yaw=%.1f"), SensorFrameId, FrontDepth,
		Openings[0].HoleDepth, Openings[1].HoleDepth, Openings[0].RimDepth, Openings[1].RimDepth,
		OpeningDetection.EstimatedLateralCm, FMath::RadiansToDegrees(OpeningDetection.FrontYawErrorRad));
	return true;
}

void AAutomatedForklift::ProcessOpeningVision()
{
	if (!PalletSensorRenderTarget || !GetWorld()) return;
	if (AutoPickupState == EAutoPickupState::Detecting && bPickupPrepositionLift) return;
	const bool bAutoNeedsAnalysis = AutoPickupState == EAutoPickupState::Detecting || AutoPickupState == EAutoPickupState::Approaching || AutoPickupState == EAutoPickupState::Aligning || AutoPickupState == EAutoPickupState::Inserting;
	const bool bPreviewNeedsAnalysis = PalletSensorDisplayMode != 0;
	const bool bExposureSweepNeedsReadback = bRgbExposureSweepActive && RgbExposureSweepPendingCaptureId > 0;
	const bool bReferenceNeedsReadback = RgbReferenceCapturePendingId > 0;
	if (!bAutoNeedsAnalysis && !bPreviewNeedsAnalysis && !bExposureSweepNeedsReadback && !bReferenceNeedsReadback && !RackHeightTarget.IsSet()) return;
	if ((bExposureSweepNeedsReadback || bReferenceNeedsReadback) && !RgbExposureSweepCaptureFence.IsFenceComplete())
	{
		LastPixelReadStatus = TEXT("waiting for same-cycle GPU capture fence");
		return;
	}
	if (bExposureSweepNeedsReadback || bReferenceNeedsReadback) VisionProcessElapsed = VisionProcessIntervalSeconds;
	VisionProcessElapsed += GetWorld()->GetDeltaSeconds(); if (VisionProcessElapsed < VisionProcessIntervalSeconds) return; VisionProcessElapsed = 0.f;
	if (SensorFrameId <= 0 || SensorFrameId == LastProcessedSensorFrameId) { LastPixelReadStatus = SensorFrameId <= 0 ? TEXT("capture frame not available") : TEXT("waiting for next capture frame"); return; }
	LastProcessedSensorFrameId = SensorFrameId;
	const double VisionStartSeconds = FPlatformTime::Seconds();
	++LastVisionFrameNumber; LastVisionProcessTime = GetWorld()->GetTimeSeconds(); LastVisionCandidateCount = -1; bLastVisionHadValidPair = false; bLastVisionPartialTargetEvidence = false; OpeningDetection = FOpeningDetection(); VisionCandidates.Reset(); VisionPairDiagnostics.Reset(); VisionSubdivisionCells.Reset(); VisionSubdivisionDepths.Reset(); VisionSubdivisionDiagnostics.Reset(); LastVisionFailureReason.Reset(); LastVisionStageStatus = TEXT("RGB coarse/merge pending");
	FTextureRenderTargetResource* Resource = PalletSensorRenderTarget->GameThread_GetRenderTargetResource(); TArray<FColor> Pixels;
	if (!Resource || !Resource->ReadPixels(Pixels) || Pixels.Num() != PalletSensorWidthPx * PalletSensorHeightPx) { bLastVisionReadSucceeded = false; LastPixelReadStatus = TEXT("read failed"); LastVisionFailureReason = TEXT("Camera render target pixels unavailable"); return; }
	LastVisionRgbReadMs = static_cast<float>((FPlatformTime::Seconds()-VisionStartSeconds)*1000.0);
	// Preserve exactly what the detector consumes.  It is never converted back
	// into the render target; O mode 5 only visualizes this CPU copy for a direct
	// RT -> ReadPixels -> HUD comparison.
	LatestRgbCpuPixels = Pixels;
	uint8 MinR = 255, MinG = 255, MinB = 255, MaxR = 0, MaxG = 0, MaxB = 0;
	uint64 SumR = 0, SumG = 0, SumB = 0;
	int32 WhiteSaturated = 0;
	for (const FColor& Pixel : Pixels)
	{
		MinR = FMath::Min(MinR, Pixel.R); MinG = FMath::Min(MinG, Pixel.G); MinB = FMath::Min(MinB, Pixel.B);
		MaxR = FMath::Max(MaxR, Pixel.R); MaxG = FMath::Max(MaxG, Pixel.G); MaxB = FMath::Max(MaxB, Pixel.B);
		SumR += Pixel.R; SumG += Pixel.G; SumB += Pixel.B;
		if (Pixel.R >= 250 && Pixel.G >= 250 && Pixel.B >= 250) ++WhiteSaturated;
	}
	const float PixelCount = static_cast<float>(FMath::Max(1, Pixels.Num()));
	LastRgbReadStatistics = FString::Printf(TEXT("RGB CPU frame %d: R %d..%d/%.0f G %d..%d/%.0f B %d..%d/%.0f white %.1f%%"),
		SensorFrameId, MinR, MaxR, SumR / PixelCount, MinG, MaxG, SumG / PixelCount, MinB, MaxB, SumB / PixelCount,
		100.f * static_cast<float>(WhiteSaturated) / PixelCount);
	bLastVisionReadSucceeded = true; LastPixelReadStatus = TEXT("RGB read succeeded");
	if (bRgbExposureSweepActive && RgbExposureSweepPendingCaptureId == SensorFrameId)
	{
		SaveRgbExposureSweepArtifact(Pixels, PalletSensorExposureBias, SensorFrameId, TEXT("ev-sweep"));
		RgbExposureSweepPendingCaptureId = -1;
		++RgbExposureSweepStage;
		RgbExposureDiagnosticStatus = FString::Printf(TEXT("2: EV comparison %d/5 saved -> Saved/RgbExposureSweep"), RgbExposureSweepStage);
		if (RgbExposureSweepStage >= 5)
		{
			bRgbExposureSweepActive = false;
			bPalletSensorUseManualExposure = bRgbExposureSweepPreviousManual;
			PalletSensorExposureBias = RgbExposureSweepPreviousBias;
			UpdatePalletSensorSettings();
			RgbExposureDiagnosticStatus = TEXT("2: EV comparison complete -> Saved/RgbExposureSweep");
			UE_LOG(LogTemp, Warning, TEXT("[R16HD_RGB] exposure sweep complete; restored requested exposure mode/bias"));
		}
	}
	if (RgbReferenceCapturePendingId == SensorFrameId)
	{
		SaveRgbExposureSweepArtifact(Pixels, PalletSensorExposureBias, SensorFrameId, RgbReferenceCaptureLabel.IsEmpty() ? TEXT("reference") : RgbReferenceCaptureLabel);
		RgbReferenceCapturePendingId = -1;
		RgbExposureDiagnosticStatus = TEXT("5: current exposure reference saved -> Saved/RgbExposureSweep");
	}
	// RGB diagnostics deliberately continue without depth.  Automatic motion
	// later requires bDepthValid, but coarse regions/candidates remain visible
	// so a depth transport failure cannot hide the RGB diagnosis.
	const double DepthReadStartSeconds = FPlatformTime::Seconds();
	const bool bDepthAvailable = ReadSynchronizedDepthFrame();
	// Validate both openings on the assigned pallet before considering global
	// image regions from neighbouring racks or cargo. Depth contrast remains
	// mandatory; a projected model alone never authorizes fork movement.
	if (bAutoNeedsAnalysis && bDepthAvailable && TrySelectedPalletDepthDetection()) return;
	LastVisionDepthReadMs = static_cast<float>((FPlatformTime::Seconds()-DepthReadStartSeconds)*1000.0);
	const double CoarseStartSeconds = FPlatformTime::Seconds();
	const int32 W=PalletSensorWidthPx,H=PalletSensorHeightPx,Step=2,SW=W/Step,SH=H/Step;
	// HSV chroma is intentionally independent of value: a cast shadow changes V
	// far more than H/S.  Low-saturation pixels carry no unstable hue signal and
	// are resolved by luminance, RGB edges and depth later in the pipeline.
	const auto Feature=[](const FColor& C)
	{
		const float R=C.R/255.f,G=C.G/255.f,B=C.B/255.f, Hi=FMath::Max3(R,G,B), Lo=FMath::Min3(R,G,B), Delta=Hi-Lo;
		const float Sat=Hi>SMALL_NUMBER ? Delta/Hi : 0.f;
		float Hue=0.f;
		if (Sat>.08f) { if (Hi==R) Hue=FMath::Fmod((G-B)/FMath::Max(Delta,SMALL_NUMBER),6.f); else if (Hi==G) Hue=(B-R)/FMath::Max(Delta,SMALL_NUMBER)+2.f; else Hue=(R-G)/FMath::Max(Delta,SMALL_NUMBER)+4.f; Hue*=PI/3.f; }
		return Sat>.08f ? FVector(FMath::Cos(Hue)*Sat,FMath::Sin(Hue)*Sat,Sat) : FVector::ZeroVector;
	};
	const auto Bright=[](const FColor& C){return (C.R*.2126f+C.G*.7152f+C.B*.0722f)/255.f;};
	const auto Similar=[this](const FVector&A,float AL,const FVector&B,float BL,float CD,float LD){return FVector::Dist(A,B)<=CD&&FMath::Abs(AL-BL)<=LD;};
	// 1) 16x16 colour distribution analysis. Each cell retains a representative
	// colour and variation; no material hue is converted into a binary class.
	const int32 CW=FMath::Max(1,VisionCoarseGridColumns),CH=FMath::Max(1,VisionCoarseGridRows); VisionCoarseColumns=CW;VisionCoarseRows=CH;
	struct FCell{FVector C=FVector::ZeroVector;float L=0.f,V=0.f;int32 Label=-1;}; TArray<FCell> Cells;Cells.SetNum(CW*CH);VisionCoarseLabels.SetNumZeroed(CW*CH);
	for(int32 CY=0;CY<CH;++CY)for(int32 CX=0;CX<CW;++CX){FCell&Cell=Cells[CY*CW+CX];int32 N=0;const int32 X0=CX*W/CW,X1=(CX+1)*W/CW,Y0=CY*H/CH,Y1=(CY+1)*H/CH;for(int32 Y=Y0;Y<Y1;Y+=3)for(int32 X=X0;X<X1;X+=3){Cell.C+=Feature(Pixels[Y*W+X]);Cell.L+=Bright(Pixels[Y*W+X]);++N;}Cell.C/=FMath::Max(1,N);Cell.L/=FMath::Max(1,N);for(int32 Y=Y0;Y<Y1;Y+=4)for(int32 X=X0;X<X1;X+=4)Cell.V+=FVector::Dist(Feature(Pixels[Y*W+X]),Cell.C)+FMath::Abs(Bright(Pixels[Y*W+X])-Cell.L);Cell.V/=FMath::Max(1,N/2);}
	struct FRegion{int32 Label=-1,Count=0;FIntRect B;FVector C=FVector::ZeroVector;float L=0.f,T=0.f;};TArray<FRegion> Regions;TArray<int32> Queue;
	for(int32 Seed=0;Seed<Cells.Num();++Seed)if(Cells[Seed].Label<0){FRegion R;R.Label=Regions.Num();R.B=FIntRect(CW,CH,0,0);Queue.Reset();Queue.Add(Seed);Cells[Seed].Label=R.Label;for(int32 I=0;I<Queue.Num();++I){const int32 P=Queue[I],X=P%CW,Y=P/CW;const FCell&Cur=Cells[P];++R.Count;R.C+=Cur.C;R.L+=Cur.L;R.T+=Cur.V;R.B.Min.X=FMath::Min(R.B.Min.X,X);R.B.Min.Y=FMath::Min(R.B.Min.Y,Y);R.B.Max.X=FMath::Max(R.B.Max.X,X+1);R.B.Max.Y=FMath::Max(R.B.Max.Y,Y+1);for(const FIntPoint D:{FIntPoint(-1,0),FIntPoint(1,0),FIntPoint(0,-1),FIntPoint(0,1)}){const int32 NX=X+D.X,NY=Y+D.Y;if(NX<0||NX>=CW||NY<0||NY>=CH)continue;FCell&Next=Cells[NY*CW+NX];if(Next.Label<0&&Similar(Cur.C,Cur.L,Next.C,Next.L,VisionCoarseColorDistance,VisionCoarseBrightnessDistance)){Next.Label=R.Label;Queue.Add(NY*CW+NX);}}}R.C/=FMath::Max(1,R.Count);R.L/=FMath::Max(1,R.Count);R.T/=FMath::Max(1,R.Count);Regions.Add(R);}for(int32 I=0;I<Cells.Num();++I)VisionCoarseLabels[I]=Cells[I].Label;
	// Selective-Search style bottom-up proposals: retain every merge level,
	// scoring colour, luminance, texture, size and spatial adjacency.
	TArray<FRegion> CandidateRegions=Regions; TSet<uint64> UsedMergePairs; TArray<bool> ActiveRegions; ActiveRegions.Init(true, Regions.Num());
	for(int32 Pass=0;Pass<32;++Pass){int32 BA=INDEX_NONE,BB=INDEX_NONE;uint64 BestKey=0;float BestMerge=0.f;for(int32 A=0;A<Regions.Num();++A)for(int32 B=A+1;B<Regions.Num();++B){if(!ActiveRegions[A]||!ActiveRegions[B])continue;const uint64 Key=(static_cast<uint64>(A)<<32)|static_cast<uint32>(B);if(UsedMergePairs.Contains(Key))continue;const FRegion&AReg=Regions[A],&BReg=Regions[B];const bool Adjacent=!(AReg.B.Max.X<BReg.B.Min.X-1||BReg.B.Max.X<AReg.B.Min.X-1||AReg.B.Max.Y<BReg.B.Min.Y-1||BReg.B.Max.Y<AReg.B.Min.Y-1);if(!Adjacent)continue;const float Colour=1.f-FMath::Clamp(FVector::Dist(AReg.C,BReg.C)/VisionCoarseColorDistance,0.f,1.f),Light=1.f-FMath::Clamp(FMath::Abs(AReg.L-BReg.L)/VisionCoarseBrightnessDistance,0.f,1.f),Texture=1.f-FMath::Clamp(FMath::Abs(AReg.T-BReg.T)/.20f,0.f,1.f),Size=FMath::Min(AReg.Count,BReg.Count)/static_cast<float>(FMath::Max(AReg.Count,BReg.Count));const float Score=(Colour+Light+Texture+Size)*.25f;if(Score>BestMerge){BestMerge=Score;BA=A;BB=B;BestKey=Key;}}if(BA==INDEX_NONE||BestMerge<.58f)break;UsedMergePairs.Add(BestKey);const FRegion&AReg=Regions[BA],&BReg=Regions[BB];FRegion M;M.Label=CandidateRegions.Num();M.Count=AReg.Count+BReg.Count;M.C=(AReg.C*AReg.Count+BReg.C*BReg.Count)/M.Count;M.L=(AReg.L*AReg.Count+BReg.L*BReg.Count)/M.Count;M.T=(AReg.T*AReg.Count+BReg.T*BReg.Count)/M.Count;M.B=FIntRect(FMath::Min(AReg.B.Min.X,BReg.B.Min.X),FMath::Min(AReg.B.Min.Y,BReg.B.Min.Y),FMath::Max(AReg.B.Max.X,BReg.B.Max.X),FMath::Max(AReg.B.Max.Y,BReg.B.Max.Y));ActiveRegions[BA]=false;ActiveRegions[BB]=false;Regions.Add(M);ActiveRegions.Add(true);CandidateRegions.Add(M);VisionPairDiagnostics.Add(FString::Printf(TEXT("merge proposal %d: score %.2f, %d cells"),M.Label,BestMerge,M.Count));}
	LastVisionCoarseMs = static_cast<float>((FPlatformTime::Seconds()-CoarseStartSeconds)*1000.0);
	// Once a pair has been locked, preserve a *search* region around the last
	// observed pair.  This uses only previous image measurements; it is not a
	// synthetic detection and all opening boundaries below are still re-read
	// from the current source pixels.  The ROI expands after misses so a close
	// pallet cannot be rejected merely because a coarse cell clipped its edge.
	if ((AutoPickupState == EAutoPickupState::Approaching || AutoPickupState == EAutoPickupState::Aligning || (AutoPickupState == EAutoPickupState::Detecting && bDetectionBackoutReacquiringLockedTarget)) && LastTrackedOpeningDetection.bValid)
	{
		FVector2D Centre = (LastTrackedOpeningDetection.LeftCenter + LastTrackedOpeningDetection.RightCenter) * .5f;
		FVector2D Extent = LastTrackedOpeningDetection.LeftExtent + LastTrackedOpeningDetection.RightExtent;
		// Predict the *search ROI* from the 3D target measurement when the
		// carriage/camera moved.  This is not an observation: pixels are still
		// re-read and must pass the full pair/depth validation before motion resumes.
		if (bLockedTargetWorldValid && PalletSensorCapture)
		{
			const FTransform CameraFrame = PalletSensorCapture->GetComponentTransform();
			const FVector LocalFront = CameraFrame.InverseTransformPosition(LockedTargetFrontWorld);
			if (LocalFront.X > DepthMinimumCm)
			{
				const float ProjectionFocal = W/(2.f*FMath::Tan(FMath::DegreesToRadians(PalletSensorFieldOfViewDeg*.5f)));
				Centre = FVector2D(W*.5f + LocalFront.Y*ProjectionFocal/LocalFront.X, H*.5f - LocalFront.Z*ProjectionFocal/LocalFront.X);
				const float PreviousDepth = FMath::Max(1.f, LastTrackedOpeningDetection.FrontOpticalDepthCm);
				const float Scale = FMath::Clamp(PreviousDepth/LocalFront.X, .45f, 3.5f);
				Extent *= Scale;
				VisionPairDiagnostics.Add(FString::Printf(TEXT("tracked 3D ROI: z %.1fcm scale %.2f"), LocalFront.X, Scale));
			}
		}
		const float Expand = 2.5f + FMath::Min(2.f, LockedTargetMissFrames * .5f);
		const int32 MinPX = FMath::Clamp(FMath::FloorToInt(Centre.X - Extent.X * Expand - VisionFineSearchPaddingPx * 2), 0, W - 1);
		const int32 MaxPX = FMath::Clamp(FMath::CeilToInt(Centre.X + Extent.X * Expand + VisionFineSearchPaddingPx * 2), MinPX + 1, W);
		const int32 MinPY = FMath::Clamp(FMath::FloorToInt(Centre.Y - Extent.Y * Expand - VisionFineSearchPaddingPx * 2), 0, H - 1);
		const int32 MaxPY = FMath::Clamp(FMath::CeilToInt(Centre.Y + Extent.Y * Expand + VisionFineSearchPaddingPx * 2), MinPY + 1, H);
		FRegion Tracking; Tracking.Label = -100 - LockedTargetMissFrames; Tracking.B = FIntRect(MinPX * CW / W, MinPY * CH / H, FMath::Max(MinPX * CW / W + 1, MaxPX * CW / W), FMath::Max(MinPY * CH / H + 1, MaxPY * CH / H));
		// Do not average the opening interiors, floor or rear background into the
		// tracked body's representative colour.  Sample only just outside the
		// previously measured opening edges in this *current* RGB frame.
		struct FTrackedColourSample { FVector Feature; float Brightness; };
		TArray<FTrackedColourSample> RimSamples;
		for (int32 OpeningIndex = 0; OpeningIndex < 2; ++OpeningIndex)
		{
			FVector2D OpeningCenter = OpeningIndex == 0 ? LastTrackedOpeningDetection.LeftCenter : LastTrackedOpeningDetection.RightCenter;
			FVector2D OpeningExtent = OpeningIndex == 0 ? LastTrackedOpeningDetection.LeftExtent : LastTrackedOpeningDetection.RightExtent;
			if (bLockedTargetWorldValid && bDepthAvailable)
			{
				const FVector WorldPoint = OpeningIndex == 0 ? LockedTargetLeftWorld : LockedTargetRightWorld;
				const FVector LocalPoint = DepthFrameCameraTransform.InverseTransformPosition(WorldPoint);
				if (LocalPoint.X > DepthMinimumCm)
				{
					const float Focal = W / (2.f * FMath::Tan(FMath::DegreesToRadians(PalletSensorFieldOfViewDeg * .5f)));
					OpeningCenter = FVector2D(W * .5f + LocalPoint.Y * Focal / LocalPoint.X, H * .5f - LocalPoint.Z * Focal / LocalPoint.X);
					OpeningExtent *= FMath::Clamp(LastTrackedOpeningDetection.FrontOpticalDepthCm / LocalPoint.X, .45f, 3.5f);
				}
			}
			const FVector TargetLocal = DepthFrameCameraTransform.InverseTransformPosition(OpeningIndex == 0 ? LockedTargetLeftWorld : LockedTargetRightWorld);
			for (int32 Row=-2; Row<=2; ++Row) for (int32 Side : {-1, 1})
			{
				const int32 PX=FMath::Clamp(FMath::RoundToInt(OpeningCenter.X+Side*(OpeningExtent.X+6.f)),MinPX,MaxPX-1), PY=FMath::Clamp(FMath::RoundToInt(OpeningCenter.Y+Row*OpeningExtent.Y*.35f),MinPY,MaxPY-1);
				const float D = bDepthAvailable ? LatestDepthCm[PY*W+PX] : -1.f;
				if (bLockedTargetWorldValid && (!FMath::IsFinite(D) || TargetLocal.X <= DepthMinimumCm || FMath::Abs(D-TargetLocal.X) > FMath::Max(8.f, TargetLocal.X*.04f))) continue;
				RimSamples.Add({Feature(Pixels[PY*W+PX]), Bright(Pixels[PY*W+PX])});
			}
		}
		// Use current front-plane samples only. Averaging a few background or
		// fork pixels into the representative colour can merge a whole opening
		// after even a sub-pixel change in camera position.
		if (RimSamples.Num() >= 6)
		{
			RimSamples.Sort([](const FTrackedColourSample& A, const FTrackedColourSample& B) { return A.Brightness < B.Brightness; });
			Tracking.C = RimSamples[RimSamples.Num()/2].Feature;
			Tracking.L = RimSamples[RimSamples.Num()/2].Brightness;
			Tracking.Count = RimSamples.Num();
			CandidateRegions.Add(Tracking);
		}
		else VisionPairDiagnostics.Add(FString::Printf(TEXT("tracked rim samples insufficient: %d"), RimSamples.Num()));
		VisionPairDiagnostics.Add(FString::Printf(TEXT("tracked ROI: %dx%d px, miss %d"), MaxPX-MinPX, MaxPY-MinPY, LockedTargetMissFrames));
	}
	// A full-resolution body/opening pass is expensive.  During tracking, execute
	// the measured ROI first and defer the global proposals to a bounded fallback
	// set.  This prevents dozens of full-size temporary masks from stalling motion.
	TArray<FRegion> FineCandidates;
	for (const FRegion& Candidate : CandidateRegions) if (Candidate.Label < 0 && Candidate.Count >= 2) FineCandidates.Add(Candidate);
	const bool bHaveTrackedRoi = FineCandidates.Num() > 0;
	const bool bDoGlobalFallback = !bHaveTrackedRoi || LockedTargetMissFrames > 0 || (SensorFrameId % 5) == 0;
	TArray<FRegion> GlobalRegions;
	if (bDoGlobalFallback) for (const FRegion& Candidate : CandidateRegions) if (Candidate.Label >= 0 && Candidate.Count >= 2) GlobalRegions.Add(Candidate);
	// Coarse labels are generated in raster order, so taking the first ten
	// repeatedly can spend the entire budget on ceiling/background while the
	// selected target is in the middle of the image. Keep this order stable for
	// identical frames and favour ROIs near the optical centre.
	GlobalRegions.StableSort([CW,CH](const FRegion& A, const FRegion& B)
	{
		const auto Rank = [CW,CH](const FRegion& R)
		{
			const float X = .5f * (R.B.Min.X + R.B.Max.X) / FMath::Max(1, CW);
			const float Y = .5f * (R.B.Min.Y + R.B.Max.Y) / FMath::Max(1, CH);
			return FMath::Square(X-.5f) + FMath::Square(Y-.5f);
		};
		return Rank(A) < Rank(B);
	});
	for (const FRegion& Candidate : GlobalRegions)
	{
		if (FineCandidates.Num() >= VisionMaximumFineRegions) break;
		FineCandidates.Add(Candidate);
	}
	LastVisionCandidateCount = FineCandidates.Num();
	const double FineStartSeconds = FPlatformTime::Seconds();
	float Best=0.f;int32 TotalOpeningComponents=0, UsableOpeningComponents=0, TestedOpeningPairs=0;FVector2D BestLC=FVector2D::ZeroVector,BestRC=FVector2D::ZeroVector,BestLE=FVector2D::ZeroVector,BestRE=FVector2D::ZeroVector;TArray<uint8> BestRegion,BestBody,BestOpen;FIntRect BestBounds;
	// Use the selected actor only to reject RGB pairs at an impossible depth.
	// The final fork control geometry still comes from the measured RGB-D pair.
	float SelectedPalletCameraDepthCm = -1.f;
	if (AutoPickupSelectedPallet.IsValid() && PalletSensorCapture)
	{
		FVector TargetCenter, TargetExtent;
		AutoPickupSelectedPallet->GetActorBounds(true, TargetCenter, TargetExtent);
		SelectedPalletCameraDepthCm = PalletSensorCapture->GetComponentTransform().InverseTransformPosition(TargetCenter).X;
	}
	const auto PairMatchesSelectedPalletDepth = [this, W, SelectedPalletCameraDepthCm](const FVector2D& Left, const FVector2D& Right)
	{
		if (SelectedPalletCameraDepthCm <= 0.f) return true;
		const float FocalPx = W / (2.f * FMath::Tan(FMath::DegreesToRadians(PalletSensorFieldOfViewDeg * .5f)));
		const float PairDepthCm = VisionKnownOpeningCenterSpacingCm * FocalPx / FMath::Max(1.f, Right.X - Left.X);
		return FMath::Abs(PairDepthCm - SelectedPalletCameraDepthCm) <= FMath::Max(200.f, SelectedPalletCameraDepthCm * .6f);
	};
	for(const FRegion&R:FineCandidates){if(R.Count<2)continue;FIntRect B(R.B.Min.X*W/CW,R.B.Min.Y*H/CH,R.B.Max.X*W/CW,R.B.Max.Y*H/CH);B.Min.X=FMath::Max(0,B.Min.X-VisionFineSearchPaddingPx);B.Min.Y=FMath::Max(0,B.Min.Y-VisionFineSearchPaddingPx);B.Max.X=FMath::Min(W,B.Max.X+VisionFineSearchPaddingPx);B.Max.Y=FMath::Min(H,B.Max.Y+VisionFineSearchPaddingPx);const int32 LX=B.Min.X/Step,RX=FMath::Min(SW,B.Max.X/Step),TY=B.Min.Y/Step,BY=FMath::Min(SH,B.Max.Y/Step);TArray<uint8> Reg;Reg.SetNumZeroed(SW*SH);for(int32 Y=TY;Y<BY;++Y)for(int32 X=LX;X<RX;++X){const FColor&C=Pixels[(Y*Step)*W+X*Step];if(Similar(Feature(C),Bright(C),R.C,R.L,VisionFineColorDistance,VisionFineBrightnessDistance))Reg[Y*SW+X]=1;}VisionRgbBodyMask=Reg;VisionHsvBodyMask=Reg;VisionMaskWidth=SW;VisionMaskHeight=SH;
		// RGB proposes the body.  Depth then removes only pixels that are clearly
		// behind/in front of that surface, preventing similarly coloured floor or
		// rear scene from being merged into the pallet body.
		TArray<float> BodyDepths;
		if (bDepthAvailable) for (int32 Y=TY; Y<BY; ++Y) for (int32 X=LX; X<RX; ++X) if (Reg[Y*SW+X])
		{
			const float D=LatestDepthCm[(Y*Step)*W+X*Step];
			if (FMath::IsFinite(D) && D>=DepthMinimumCm && D<=DepthMaximumCm) BodyDepths.Add(D);
		}
		float BodyDepth=-1.f;
		if (BodyDepths.Num()>=12)
		{
			BodyDepths.Sort(); BodyDepth=BodyDepths[BodyDepths.Num()/2];
			int32 SurfaceSupport=0;
			for (const float D:BodyDepths) if (FMath::Abs(D-BodyDepth)<=VisionDepthBodyContinuityCm) ++SurfaceSupport;
			const bool bRepresentativeSurface=SurfaceSupport*100>=BodyDepths.Num()*55;
			if (bRepresentativeSurface)
			{
				for (int32 Y=TY;Y<BY;++Y) for (int32 X=LX;X<RX;++X)
					if (Reg[Y*SW+X] && FMath::Abs(LatestDepthCm[(Y*Step)*W+X*Step]-BodyDepth)>VisionDepthBodyContinuityCm) Reg[Y*SW+X]=0;
			}
			else
			{
				BodyDepth=-1.f;
				if (VisionPairDiagnostics.Num()<48) VisionPairDiagnostics.Add(FString::Printf(TEXT("region %d depth skipped: mixed surface support %d/%d"),R.Label,SurfaceSupport,BodyDepths.Num()));
			}
		}
		// 2) Actual 2x2 refinement on original pixels, bounded by depth and budget.
		const int32 SubdivisionStart = VisionSubdivisionCells.Num();
		int32 LeafCount = 0, MaxDepthStops = 0, MinimumSizeStops = 0, UniformStops = 0, BudgetStops = 0, SplitCount = 0;
		TFunction<void(FIntRect, int32)> Split = [&](FIntRect Cell, int32 Depth)
		{
			if (VisionSubdivisionCells.Num() >= VisionMaximumFineCells) { ++BudgetStops; return; }
			VisionSubdivisionCells.Add(Cell); VisionSubdivisionDepths.Add(Depth);
			if (Depth >= VisionMaximumSubdivisionDepth) { ++LeafCount; ++MaxDepthStops; return; }
			if (Cell.Width() <= VisionMinimumSubdivisionCellPx || Cell.Height() <= VisionMinimumSubdivisionCellPx) { ++LeafCount; ++MinimumSizeStops; return; }
			FVector Mean = FVector::ZeroVector; float MeanL = 0.f; int32 N = 0;
			for (int32 Y = Cell.Min.Y; Y < Cell.Max.Y; Y += 4) for (int32 X = Cell.Min.X; X < Cell.Max.X; X += 4) { Mean += Feature(Pixels[Y * W + X]); MeanL += Bright(Pixels[Y * W + X]); ++N; }
			Mean /= FMath::Max(1, N); MeanL /= FMath::Max(1, N);
			float Variation = 0.f;
			for (int32 Y = Cell.Min.Y; Y < Cell.Max.Y; Y += 5) for (int32 X = Cell.Min.X; X < Cell.Max.X; X += 5) Variation += FVector::Dist(Feature(Pixels[Y * W + X]), Mean) + FMath::Abs(Bright(Pixels[Y * W + X]) - MeanL);
			if (Variation / FMath::Max(1, N / 2) < .10f) { ++LeafCount; ++UniformStops; return; }
			++SplitCount;
			const int32 MX = (Cell.Min.X + Cell.Max.X) / 2, MY = (Cell.Min.Y + Cell.Max.Y) / 2;
			Split(FIntRect(Cell.Min.X, Cell.Min.Y, MX, MY), Depth + 1);
			Split(FIntRect(MX, Cell.Min.Y, Cell.Max.X, MY), Depth + 1);
			Split(FIntRect(Cell.Min.X, MY, MX, Cell.Max.Y), Depth + 1);
			Split(FIntRect(MX, MY, Cell.Max.X, Cell.Max.Y), Depth + 1);
		};
		Split(B, 0);
		if (VisionSubdivisionDiagnostics.Num() < 32)
		{
			VisionSubdivisionDiagnostics.Add(FString::Printf(TEXT("region %d ROI %dx%d: cells=%d leaves=%d splits=%d stop(depth=%d size=%d uniform=%d budget=%d)"), R.Label, B.Width(), B.Height(), VisionSubdivisionCells.Num() - SubdivisionStart, LeafCount, SplitCount, MaxDepthStops, MinimumSizeStops, UniformStops, BudgetStops));
		}
		// The quadtree is not merely debug output: every subdivided cell is
		// re-evaluated from the original render-target pixels and replaces the
		// coarse body decision at the corresponding Step=2 samples.  Mixed edge
		// cells therefore change the downstream opening components/pairs.
		for(int32 CellIndex=SubdivisionStart;CellIndex<VisionSubdivisionCells.Num();++CellIndex){if(VisionSubdivisionDepths[CellIndex]<=0)continue;const FIntRect&Cell=VisionSubdivisionCells[CellIndex];const int32 CX0=FMath::Clamp(Cell.Min.X/Step,LX,RX),CX1=FMath::Clamp((Cell.Max.X+Step-1)/Step,LX,RX),CY0=FMath::Clamp(Cell.Min.Y/Step,TY,BY),CY1=FMath::Clamp((Cell.Max.Y+Step-1)/Step,TY,BY);for(int32 Y=CY0;Y<CY1;++Y)for(int32 X=CX0;X<CX1;++X){int32 BodyVotes=0,Samples=0;for(int32 PY=Y*Step;PY<FMath::Min(H,Y*Step+Step);++PY)for(int32 PX=X*Step;PX<FMath::Min(W,X*Step+Step);++PX){const FColor&PC=Pixels[PY*W+PX];const float PD=bDepthAvailable?LatestDepthCm[PY*W+PX]:BodyDepth;const bool bColour=Similar(Feature(PC),Bright(PC),R.C,R.L,VisionFineColorDistance,VisionFineBrightnessDistance);const bool bDepthOK=BodyDepth<=0.f||!FMath::IsFinite(PD)||FMath::Abs(PD-BodyDepth)<=VisionDepthBodyContinuityCm;if(bColour&&bDepthOK)++BodyVotes;++Samples;}Reg[Y*SW+X]=(BodyVotes*2>=Samples)?1:0;}}VisionQuadTreeBodyMask=Reg;
		TArray<uint8> Open;Open.SetNumZeroed(SW*SH);for(int32 Y=TY;Y<BY;++Y)for(int32 X=LX;X<RX;++X)if(!Reg[Y*SW+X]){const FColor&C=Pixels[(Y*Step)*W+X*Step];const bool bRgbContrast=FVector::Dist(Feature(C),R.C)+FMath::Abs(Bright(C)-R.L)>=VisionOpeningMinimumContrast;const float D=bDepthAvailable?LatestDepthCm[(Y*Step)*W+X*Step]:-1.f;const bool bDepthContradiction=BodyDepth>0.f&&FMath::IsFinite(D)&&D<BodyDepth-VisionDepthOpeningContrastCm*.5f;/* Depth supports a recess, but cannot erase a real RGB opening merely because it sees a crossrail at the front. */Open[Y*SW+X]=(bRgbContrast&&!bDepthContradiction)?1:0;}
		// Retain the current candidate stages even when pair validation later
		// fails; this makes the first failure artifact inspectable rather than
		// leaving only a stale last-success mask on the HUD/disk.
		VisionRegionMask=Reg; VisionBodyMask=Reg; VisionMask=Open; VisionMaskWidth=SW; VisionMaskHeight=SH; VisionBodyBounds=FIntRect(LX,TY,RX,BY);
		struct FC{FVector2D C,E;int32 A,Contact;bool Edge;};TArray<FC> Cs;TArray<uint8> Work=Open;
		for(int32 Seed=0;Seed<Work.Num();++Seed)if(Work[Seed]){Queue.Reset();Queue.Add(Seed);Work[Seed]=0;int32 MinX=SW,MaxX=0,MinY=SH,MaxY=0;for(int32 I=0;I<Queue.Num();++I){const int32 P=Queue[I],X=P%SW,Y=P/SW;MinX=FMath::Min(MinX,X);MaxX=FMath::Max(MaxX,X);MinY=FMath::Min(MinY,Y);MaxY=FMath::Max(MaxY,Y);for(int32 DY=-1;DY<=1;++DY)for(int32 DX=-1;DX<=1;++DX){const int32 NX=X+DX,NY=Y+DY;if(NX>=LX&&NX<RX&&NY>=TY&&NY<BY&&Work[NY*SW+NX]){Work[NY*SW+NX]=0;Queue.Add(NY*SW+NX);}}}int32 Contact=0;for(int32 X=MinX;X<=MaxX;++X){Contact+=Reg[FMath::Max(TY,MinY-1)*SW+X];Contact+=Reg[FMath::Min(BY-1,MaxY+1)*SW+X];}for(int32 Y=MinY;Y<=MaxY;++Y){Contact+=Reg[Y*SW+FMath::Max(LX,MinX-1)];Contact+=Reg[Y*SW+FMath::Min(RX-1,MaxX+1)];}const float BW=(MaxX-MinX+1)*Step,BH=(MaxY-MinY+1)*Step;const bool Edge=MinX<=0||MaxX>=SW-1||MinY<=0||MaxY>=SH-1;const bool bRoiClipped=MinX<=LX||MaxX>=RX-1||MinY<=TY||MaxY>=BY-1;++TotalOpeningComponents;const bool bUsable=Queue.Num()>=12&&BW>=12&&BH>=8&&Contact>=2&&!Edge;if(bUsable){++UsableOpeningComponents;const FVector2D CandidateCenter((MinX+MaxX+1)*Step*.5f,(MinY+MaxY+1)*Step*.5f),CandidateExtent(BW*.5f,BH*.5f);VisionCandidates.Add({CandidateCenter,CandidateExtent,Queue.Num(),false,bRoiClipped,bRoiClipped?TEXT("opening proposal touches ROI boundary"):TEXT("opening proposal awaiting pair/depth validation")});if(bRoiClipped&&VisionPairDiagnostics.Num()<48)VisionPairDiagnostics.Add(FString::Printf(TEXT("region %d opening touches ROI boundary; retained for expanded/global search"),R.Label));Cs.Add({CandidateCenter,CandidateExtent,Queue.Num(),Contact,Edge});}else if(VisionPairDiagnostics.Num()<48)VisionPairDiagnostics.Add(FString::Printf(TEXT("region %d opening reject: area=%d size=%.0fx%.0f contact=%d edge=%d"),R.Label,Queue.Num(),BW,BH,Contact,Edge));}
		// Depth geometry rejects dark regions painted on the floor.  The four
		// material-border samples are unprojected to world space; a floor patch has
		// a normal close to world up, while a pallet front is approximately vertical.
		const float GeometryFocal=W/(2.f*FMath::Tan(FMath::DegreesToRadians(PalletSensorFieldOfViewDeg*.5f)));
		const auto PixelToWorld=[&](int32 PX,int32 PY,FVector& Out)->bool
		{
			if (!bDepthAvailable) return false; PX=FMath::Clamp(PX,0,W-1); PY=FMath::Clamp(PY,0,H-1);
			const float D=LatestDepthCm[PY*W+PX]; if (!FMath::IsFinite(D)||D<DepthMinimumCm||D>DepthMaximumCm) return false;
			const FVector CameraPoint(D,(PX-W*.5f)*D/GeometryFocal,-(PY-H*.5f)*D/GeometryFocal);
			Out=DepthFrameCameraTransform.TransformPosition(CameraPoint); return true;
		};
		const auto IsFloorPatch=[&](const FC& Candidate,float& OutUpDot,bool& bFrontMeasured)->bool
		{
			OutUpDot=0.f; bFrontMeasured=false; FVector Left,Right,Top,Bottom;
			const int32 X0=FMath::RoundToInt(Candidate.C.X-Candidate.E.X-5.f), X1=FMath::RoundToInt(Candidate.C.X+Candidate.E.X+5.f), Y0=FMath::RoundToInt(Candidate.C.Y-Candidate.E.Y-5.f), Y1=FMath::RoundToInt(Candidate.C.Y+Candidate.E.Y+5.f), MX=FMath::RoundToInt(Candidate.C.X), MY=FMath::RoundToInt(Candidate.C.Y);
			if (!PixelToWorld(X0,MY,Left)||!PixelToWorld(X1,MY,Right)||!PixelToWorld(MX,Y0,Top)||!PixelToWorld(MX,Y1,Bottom)) return false;
			bFrontMeasured=true;
			const FVector Normal=FVector::CrossProduct(Right-Left,Bottom-Top).GetSafeNormal();
			if (Normal.IsNearlyZero()) return false; OutUpDot=FMath::Abs(FVector::DotProduct(Normal,FVector::UpVector)); return OutUpDot>.65f;
		};
		TArray<FC> FrontComponents; FrontComponents.Reserve(Cs.Num());
		for (const FC& Candidate : Cs)
		{
			float UpDot=0.f; bool bFrontMeasured=false;
			if (!bDepthAvailable || !IsFloorPatch(Candidate,UpDot,bFrontMeasured) && !bFrontMeasured) { if(VisionPairDiagnostics.Num()<48) VisionPairDiagnostics.Add(FString::Printf(TEXT("region %d opening reject: no valid front-rim depth"),R.Label)); }
			else if (IsFloorPatch(Candidate,UpDot,bFrontMeasured)) { if(VisionPairDiagnostics.Num()<48) VisionPairDiagnostics.Add(FString::Printf(TEXT("region %d opening reject: depth front is floor plane upDot %.2f"),R.Label,UpDot)); }
			else FrontComponents.Add(Candidate);
		}
		Cs=MoveTemp(FrontComponents);
		for(int32 A=0;A<Cs.Num();++A)for(int32 D=A+1;D<Cs.Num();++D){++TestedOpeningPairs;FC L=Cs[A],RR=Cs[D];if(L.C.X>RR.C.X)Swap(L,RR);const float Sep=RR.C.X-L.C.X,Width=L.E.X+RR.E.X,HD=FMath::Abs(L.C.Y-RR.C.Y),SD=FMath::Abs(L.E.X-RR.E.X)/FMath::Max(1.f,FMath::Max(L.E.X,RR.E.X)),Ratio=Sep/FMath::Max(1.f,Width),Expected=VisionKnownOpeningCenterSpacingCm/FMath::Max(1.f,VisionKnownOpeningWidthCm),MaxHD=FMath::Max(12.f,(L.E.Y+RR.E.Y)*.75f);const bool Good=SD<=.55f&&HD<=MaxHD&&Ratio>=.35f&&Ratio<=4.5f;const float Score=FMath::Clamp(((1.f-SD)+(1.f-HD/MaxHD)+(1.f-FMath::Abs(Ratio-Expected)/Expected)+FMath::Min(1.f,(L.Contact+RR.Contact)/12.f))*.25f,0.f,1.f);VisionPairDiagnostics.Add(FString::Printf(TEXT("region %d pair: contact %d/%d widthDiff %.2f level %.1f/%.1f ratio %.2f score %.2f%s"),R.Label,L.Contact,RR.Contact,SD,HD,MaxHD,Ratio,Score,Good?TEXT(""):TEXT(" rejected")));if(Good&&PairMatchesSelectedPalletDepth(L.C,RR.C)&&Score>=MinimumOpeningConfidence&&Score>Best){Best=Score;BestLC=L.C;BestRC=RR.C;BestLE=L.E;BestRE=RR.E;BestRegion=Reg;BestBody=Reg;BestOpen=Open;BestBounds=FIntRect(LX,TY,RX,BY);}}
	}
	if(Best<MinimumOpeningConfidence)
	{
		if (bAutoNeedsAnalysis && bDepthAvailable && TrySelectedPalletDepthDetection()) return;
		// A component inside the predicted target ROI with valid depth is useful
		// partial evidence for reacquisition, but never sufficient to move or to
		// overwrite the locked target geometry.
		bLastVisionPartialTargetEvidence = bHaveTrackedRoi && bDepthAvailable && UsableOpeningComponents > 0;
		// Initial full-frame searching is not a tracker miss.  Only a lost trusted
		// target expands the ROI and advances the reacquire failure counter.
		if (LastTrackedOpeningDetection.bValid) ++LockedTargetMissFrames;
		else LockedTargetMissFrames = 0;
		if (LastVisionSuccessSensorFrameId >= 0 && FirstVisionFailureAfterSuccessSensorFrameId < 0) FirstVisionFailureAfterSuccessSensorFrameId = SensorFrameId;
		LastVisionFineMs = static_cast<float>((FPlatformTime::Seconds()-FineStartSeconds)*1000.0);
		LastVisionTotalMs = static_cast<float>((FPlatformTime::Seconds()-VisionStartSeconds)*1000.0); LastVisionMaxMs = FMath::Max(LastVisionMaxMs, LastVisionTotalMs);
		LastVisionStageStatus=FString::Printf(TEXT("fine regions=%d/%d; opening components=%d usable=%d pairs=%d; depth=%s"), FineCandidates.Num(), CandidateRegions.Num(), TotalOpeningComponents, UsableOpeningComponents, TestedOpeningPairs, bDepthAvailable?TEXT("available"):TEXT("unavailable"));
		const TCHAR* FailureStage = !bDepthAvailable ? TEXT("depth-capture-unavailable") : (UsableOpeningComponents < 2 ? TEXT("opening-candidates-insufficient") : (TestedOpeningPairs == 0 ? TEXT("front-depth-rejected-before-pair") : TEXT("pair-geometry-rejected")));
		LastVisionFailureReason=FString::Printf(TEXT("%s: %s; tracked target miss %d"), FailureStage, *LastVisionStageStatus, LockedTargetMissFrames);
		if (bAutoNeedsAnalysis && !bPickupPrepositionLift && !bSavedFirstVisionFailureArtifact) { SaveVisionTransitionArtifacts(Pixels, false); bSavedFirstVisionFailureArtifact = true; }
		UE_LOG(LogTemp, Warning, TEXT("[R16HD_AUTO_VISION] target=%s frame=%d result=failed misses=%d lastAge=%.2fs reason=%s"), LockedTargetId > 0 ? TEXT("locked") : TEXT("searching"), LastVisionFrameNumber, LockedTargetMissFrames, LastTrackedOpeningTime > -BIG_NUMBER*.5f ? GetWorld()->GetTimeSeconds()-LastTrackedOpeningTime : -1.f, *LastVisionFailureReason);
		return;
	}
	LastVisionFineMs = static_cast<float>((FPlatformTime::Seconds()-FineStartSeconds)*1000.0);
	LastVisionTotalMs = static_cast<float>((FPlatformTime::Seconds()-VisionStartSeconds)*1000.0); LastVisionMaxMs = FMath::Max(LastVisionMaxMs, LastVisionTotalMs);
	VisionRegionMask=MoveTemp(BestRegion);VisionBodyMask=MoveTemp(BestBody);VisionMask=MoveTemp(BestOpen);VisionMaskWidth=SW;VisionMaskHeight=SH;VisionBodyBounds=BestBounds;VisionCandidates.Add({BestLC,BestLE,0,true,false,TEXT("selected opening")});VisionCandidates.Add({BestRC,BestRE,0,true,false,TEXT("selected opening")});
	const float Sep=BestRC.X-BestLC.X,Focal=W/(2.f*FMath::Tan(FMath::DegreesToRadians(PalletSensorFieldOfViewDeg*.5f)));OpeningDetection.bValid=true;OpeningDetection.Confidence=Best;OpeningDetection.TimestampSeconds=GetWorld()->GetTimeSeconds();bLastVisionHadValidPair=true;OpeningDetection.LeftCenter=BestLC;OpeningDetection.RightCenter=BestRC;OpeningDetection.LeftExtent=BestLE;OpeningDetection.RightExtent=BestRE;OpeningDetection.EstimatedDistanceCm=VisionKnownOpeningCenterSpacingCm*Focal/FMath::Max(1.f,Sep);OpeningDetection.MonocularDistanceCm=OpeningDetection.EstimatedDistanceCm;const float CenterX=(BestLC.X+BestRC.X)*.5f;OpeningDetection.EstimatedLateralCm=PalletSensorLateralOffsetFromCenterCm+(CenterX-W*.5f)*OpeningDetection.EstimatedDistanceCm/Focal;if (bDepthAvailable) UpdateDepthForOpeningDetection();
	const float RgbDepthDifferenceCm = OpeningDetection.bDepthValid ? FMath::Abs(OpeningDetection.FrontOpticalDepthCm-OpeningDetection.MonocularDistanceCm) : BIG_NUMBER;
	OpeningDetection.bControlEligible = OpeningDetection.bDepthValid && RgbDepthDifferenceCm <= DepthRgbDisagreementCm;
	if (!OpeningDetection.bControlEligible)
	{
		LastVisionFailureReason=FString::Printf(TEXT("depth-validation-rejected: mono %.1fcm front %s delta %s (limit %.1fcm)"), OpeningDetection.MonocularDistanceCm, OpeningDetection.bDepthValid ? *FString::Printf(TEXT("%.1fcm"), OpeningDetection.FrontOpticalDepthCm) : TEXT("unmeasured"), OpeningDetection.bDepthValid ? *FString::Printf(TEXT("%.1fcm"), RgbDepthDifferenceCm) : TEXT("unmeasured"), DepthRgbDisagreementCm);
		if (bSavedLastValidVisionArtifact && !bSavedFirstVisionFailureArtifact) { SaveVisionTransitionArtifacts(Pixels, false); bSavedFirstVisionFailureArtifact = true; }
	}
	// Reject a discontinuous candidate rather than silently switching targets.
	if ((AutoPickupState == EAutoPickupState::Approaching || AutoPickupState == EAutoPickupState::Aligning) && LastTrackedOpeningDetection.bValid)
	{
		const FVector2D OldCentre=(LastTrackedOpeningDetection.LeftCenter+LastTrackedOpeningDetection.RightCenter)*.5f;
		const FVector2D NewCentre=(BestLC+BestRC)*.5f;
		const float AllowedShift=FMath::Max(90.f, (LastTrackedOpeningDetection.LeftExtent.X+LastTrackedOpeningDetection.RightExtent.X)*3.f);
		const float ForwardTravel = FVector::DotProduct(GetActorLocation()-LastTrackedActorLocation, GetActorForwardVector());
		const float ExpectedDistance = FMath::Max(30.f, LastTrackedOpeningDetection.EstimatedDistanceCm-FMath::Max(0.f,ForwardTravel));
		const float ExpectedSeparation = LastTrackedOpeningSeparationPx * LastTrackedOpeningDetection.EstimatedDistanceCm / ExpectedDistance;
		const float SeparationRatio = LastTrackedOpeningSeparationPx > SMALL_NUMBER ? Sep / LastTrackedOpeningSeparationPx : 1.f;
		const bool bDistanceRegressedWhileForward = ForwardTravel > 5.f && OpeningDetection.EstimatedDistanceCm > LastTrackedOpeningDetection.EstimatedDistanceCm + 12.f;
		const bool bScaleInconsistent = ForwardTravel > 5.f && (Sep < ExpectedSeparation*.60f || Sep > ExpectedSeparation*1.70f);
		if (FVector2D::Distance(OldCentre,NewCentre)>AllowedShift)
		{
			OpeningDetection.bValid=false; bLastVisionHadValidPair=false; ++LockedTargetMissFrames;
			LastVisionFailureReason=FString::Printf(TEXT("candidate changed target: %.0fpx > %.0fpx"), FVector2D::Distance(OldCentre,NewCentre), AllowedShift);
			if (bSavedLastValidVisionArtifact && !bSavedFirstVisionFailureArtifact) { SaveVisionTransitionArtifacts(Pixels, false); bSavedFirstVisionFailureArtifact = true; }
			UE_LOG(LogTemp, Warning, TEXT("[R16HD_AUTO_VISION] target continuity rejected: %s"), *LastVisionFailureReason);
			return;
		}
		if (bDistanceRegressedWhileForward || bScaleInconsistent)
		{
			OpeningDetection.bValid=false; bLastVisionHadValidPair=false; ++LockedTargetMissFrames;
			LastVisionFailureReason=FString::Printf(TEXT("tracked pair scale/range inconsistent: forward %.1fcm sep %.1f/%.1f ratio %.2f distance %.1f<- %.1f"), ForwardTravel, Sep, ExpectedSeparation, SeparationRatio, OpeningDetection.EstimatedDistanceCm, LastTrackedOpeningDetection.EstimatedDistanceCm);
			if (bSavedLastValidVisionArtifact && !bSavedFirstVisionFailureArtifact) { SaveVisionTransitionArtifacts(Pixels, false); bSavedFirstVisionFailureArtifact = true; }
			UE_LOG(LogTemp, Warning, TEXT("[R16HD_AUTO_VISION] target measurement rejected: %s"), *LastVisionFailureReason);
			return;
		}
	}
	if (OpeningDetection.bControlEligible && AutoPickupSelectedPallet.IsValid() && ForkCarriage && bAutoNeedsAnalysis)
	{
		FVector Center, Extent; AutoPickupSelectedPallet->GetActorBounds(true, Center, Extent);
		const FVector Observed = ForkCarriage->GetComponentTransform().TransformPosition(OpeningDetection.OpeningCenterInForkCm);
		const FBox TargetBounds(Center - Extent - FVector(30.f), Center + Extent + FVector(30.f));
		if (!TargetBounds.IsInsideOrOn(Observed))
		{
			OpeningDetection.bControlEligible = false;
			LastVisionFailureReason = TEXT("target-mismatch: RGB-D observation outside selected pallet association bounds");
			if (bSavedLastValidVisionArtifact && !bSavedFirstVisionFailureArtifact) { SaveVisionTransitionArtifacts(Pixels, false); bSavedFirstVisionFailureArtifact = true; }
			UE_LOG(LogTemp, Warning, TEXT("[R16HD_AUTO_VISION] sensor=%d analysis=%d %s"), SensorFrameId, LastVisionFrameNumber, *LastVisionFailureReason);
		}
	}
	LastVisionStageStatus=FString::Printf(TEXT("RGB body/opening/pair accepted; depth %s; control %s"), OpeningDetection.bDepthValid ? TEXT("front measured") : TEXT("not usable"), OpeningDetection.bControlEligible ? TEXT("eligible") : TEXT("held"));
	// Preserve the last trusted target when a newly observed pair is merely a
	// measurable RGB-D candidate.  In particular, do not let distant shelves
	// or background geometry overwrite position/scale/time used for control.
	if (OpeningDetection.bControlEligible)
	{
		LastTrackedOpeningDetection=OpeningDetection; LastTrackedOpeningTime=OpeningDetection.TimestampSeconds; LastTrackedActorLocation=GetActorLocation(); LastTrackedOpeningSeparationPx=Sep; LockedTargetMissFrames=0; bLastVisionPartialTargetEvidence=false; LastVisionSuccessSensorFrameId=SensorFrameId; FirstVisionFailureAfterSuccessSensorFrameId=-1;
		// Once detecting has assigned an ID, measurements may update only this
		// continuity-checked target's world geometry.  No actor metadata enters it.
		if (LockedTargetId > 0) UpdateLockedTargetWorldMeasurement(OpeningDetection);
	}
	if (OpeningDetection.bControlEligible && bAutoNeedsAnalysis)
	{
		// Snapshot all channels and diagnostics now, while they still belong to
		// this exact successful analysis.  A later failure may overwrite them.
		SaveVisionTransitionArtifacts(Pixels, true);
		LastSuccessfulVisionPixels = Pixels; bSavedLastValidVisionArtifact = true; bSavedFirstVisionFailureArtifact = false;
	}
	UE_LOG(LogTemp, Log, TEXT("[R16HD_AUTO_VISION] target=locked frame=%d pair=(%.0f,%.0f)-(%.0f,%.0f) dist=%.1f lateral=%.1f confidence=%.2f"), LastVisionFrameNumber, BestLC.X, BestLC.Y, BestRC.X, BestRC.Y, OpeningDetection.EstimatedDistanceCm, OpeningDetection.EstimatedLateralCm, Best);
}
#if 0 // orphaned state-string tail from merge

	switch (State) { case EAutoPickupState::Idle: return TEXT("대기"); case EAutoPickupState::Detecting: return TEXT("인식 중"); case EAutoPickupState::Aligning: return TEXT("정렬 중"); case EAutoPickupState::Inserting: return TEXT("삽입 중"); case EAutoPickupState::Lifting: return TEXT("인양 중"); case EAutoPickupState::Complete: return TEXT("완료"); case EAutoPickupState::Stopped: return TEXT("중지"); default: return TEXT("실패"); }
}

#endif
void AAutomatedForklift::BeginDetectionSearchMovement(int32 Retry)
{
	if (!bDetectionSearchOriginValid || !AutoPickupSelectedPallet.IsValid()) { bDetectionBackoutActive = false; return; }
	DetectionBackoutStart = GetActorLocation();
	DetectionBackoutForward = GetActorForwardVector().GetSafeNormal2D();
	DetectionBackoutTargetCm = FMath::Clamp(40.f + 10.f * Retry, 40.f, 120.f);
	// Return only over ground already traversed while searching. Never advance
	// closer to the pallet than the position where this search started.
	const float Distance = FVector::Dist2D(DetectionBackoutStart, DetectionSearchTargetAnchor);
	const float InitialDistance = FVector::Dist2D(DetectionSearchOrigin, DetectionSearchTargetAnchor);
	bDetectionSearchForward = Retry % 5 >= 3 && Distance > InitialDistance + 10.f;
	bDetectionBackoutActive = true;
}

#if 0 // duplicate pre-RGB-D auto-pickup/HUD/vision branch
void AAutomatedForklift::ClearAutomaticCommands() { DriveInput = SteerInput = LiftInput = ReachInput = SideShiftInput = 0.f; }
void AAutomatedForklift::SetAutoPickupState(EAutoPickupState NewState, const FString& Status)
{
	AutoPickupState = NewState; AutoPickupStatus = Status; AutoPickupStateElapsed = 0.f;
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_AUTO_PICK] state=%s reason=%s"), *AutoPickupStateToString(NewState), *Status);
}
void AAutomatedForklift::CancelAutoPickup(const FString& Reason, bool bFailure)
{
	ClearAutomaticCommands();
	SetAutoPickupState(bFailure ? EAutoPickupState::Failed : EAutoPickupState::Stopped, Reason);
}
void AAutomatedForklift::ToggleAutoPickup()
{
	StopNavigation();
	LastButtonInput = TEXT("시작"); LastButtonClickTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	if (AutoPickupState == EAutoPickupState::Detecting || AutoPickupState == EAutoPickupState::Aligning || AutoPickupState == EAutoPickupState::Inserting || AutoPickupState == EAutoPickupState::Lifting) { LastButtonInput = TEXT("중지"); CancelAutoPickup(TEXT("사용자가 작업 중지 버튼을 선택"), false); return; }
	if (!bPalletSensorCaptureActive) { SetAutoPickupState(EAutoPickupState::Failed, TEXT("카메라 캡처가 꺼져 있음 — N 키 또는 설정 확인 필요")); return; }
	if (LiftCm > 3.f || ReachCm > 3.f) { SetAutoPickupState(EAutoPickupState::Failed, TEXT("수동 초기화 필요 — 포크 하강 및 리치 후퇴")); return; }
	OpeningStableFrames = AlignmentStableFrames = 0; LastVisionCandidateCount = -1; LastVisionFrameNumber = 0; LastVisionProcessTime = -BIG_NUMBER; bLastVisionReadSucceeded = bLastVisionHadValidPair = false; LastPixelReadStatus = TEXT("카메라 프레임 대기"); LastAlignmentLateralErrorCm = LastAlignmentLiftCorrectionCm = LastAutoInsertionTravelCm = LastPhysicalPalletRiseCm = AutoRequiredForwardTravelCm = AutoMaximumForwardTravelCm = -BIG_NUMBER; bLastAutoDriveBlocked = bLastPhysicalPalletContact = false;
	SetAutoPickupState(EAutoPickupState::Detecting, TEXT("시작 버튼 입력됨 — 안정적인 삽입구 쌍 영상 대기 중"));
}

void AAutomatedForklift::NotifyAutoPickupButtonClick(bool bInsideButton, const FVector2D& ScreenPosition)
{
	LastButtonClickTime = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	LastButtonInput = bInsideButton ? TEXT("버튼 영역 클릭") : TEXT("버튼 밖 좌클릭");
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_AUTO_PICK_UI] forklift=%s click=(%.0f,%.0f) inside=%d state=%s"), *GetName(), ScreenPosition.X, ScreenPosition.Y, bInsideButton, *AutoPickupStateToString(AutoPickupState));
	if (bInsideButton) ToggleAutoPickup();
}

void AAutomatedForklift::GetAutoPickupDiagnosticLines(TArray<FString>& OutLines) const
{
	OutLines.Reset(); const float Now = GetWorld() ? GetWorld()->GetTimeSeconds() : 0.f;
	const auto AgeText = [Now](float Time) { return Time <= -BIG_NUMBER * .5f ? FString(TEXT("미측정")) : FString::Printf(TEXT("%.1fs"), FMath::Max(0.f, Now - Time)); };
	const auto ValueText = [](float Value, const TCHAR* Unit) { return Value <= -BIG_NUMBER * .5f ? FString(TEXT("미측정")) : FString::Printf(TEXT("%.1f%s"), Value, Unit); };
	OutLines.Add(FString::Printf(TEXT("상태: %s"), *AutoPickupStateToString(AutoPickupState)));
	OutLines.Add(FString::Printf(TEXT("버튼: %s (%s 전)"), *LastButtonInput, *AgeText(LastButtonClickTime)));
	OutLines.Add(FString::Printf(TEXT("단계: %.1fs — %s"), AutoPickupStateElapsed, *AutoPickupStatus));
	OutLines.Add(FString::Printf(TEXT("영상: 캡처 %s / RT %s / 처리 #%d (%s 전) / 픽셀 %s"), bPalletSensorCaptureActive ? TEXT("켜짐") : TEXT("꺼짐"), PalletSensorRenderTarget ? TEXT("유효") : TEXT("없음"), LastVisionFrameNumber, *AgeText(LastVisionProcessTime), *LastPixelReadStatus));
	OutLines.Add(FString::Printf(TEXT("이진화: 밝기<58 / 4px 축소 / 동적 ROI 시작 %s"), LastVisionSearchStartY >= 0 ? *FString::FromInt(LastVisionSearchStartY * 4) : TEXT("미측정")));
	OutLines.Add(FString::Printf(TEXT("인식: 후보 %s / 쌍 %s / 신뢰도 %s / 안정 %d/3"), LastVisionCandidateCount >= 0 ? *FString::FromInt(LastVisionCandidateCount) : TEXT("미측정"), bLastVisionHadValidPair ? TEXT("유효") : TEXT("없음"), OpeningDetection.TimestampSeconds > -BIG_NUMBER * .5f ? *FString::Printf(TEXT("%.2f"), OpeningDetection.Confidence) : TEXT("미측정"), OpeningStableFrames));
	if (VisionPairDiagnostics.IsEmpty()) OutLines.Add(TEXT("쌍 판정: 미측정 또는 후보 부족"));
	else for (int32 Index = 0; Index < FMath::Min(2, VisionPairDiagnostics.Num()); ++Index) OutLines.Add(VisionPairDiagnostics[Index]);
	OutLines.Add(FString::Printf(TEXT("정렬: 좌우 %s / 높이 %s / 명령 E/Q %.2f Z/C %.2f / 실제 높이 %.1f 좌우 %.1f"), *ValueText(LastAlignmentLateralErrorCm, TEXT("cm")), *ValueText(LastAlignmentLiftCorrectionCm, TEXT("cm")), LiftInput, SideShiftInput, LiftCm, SideShiftCm));
	OutLines.Add(FString::Printf(TEXT("삽입: W/S %.2f / 이동 %s / 목표 %s / 차단 %s"), DriveInput, *ValueText(LastAutoInsertionTravelCm, TEXT("cm")), *ValueText(AutoRequiredForwardTravelCm, TEXT("cm")), bLastAutoDriveBlocked ? TEXT("예") : TEXT("아니오")));
	OutLines.Add(FString::Printf(TEXT("인양: E/Q %.2f / 파레트 접촉 %s / 상승 %s"), LiftInput, bLastPhysicalPalletContact ? TEXT("확인") : TEXT("미확인"), *ValueText(LastPhysicalPalletRiseCm, TEXT("cm"))));
}

void AAutomatedForklift::ProcessOpeningVision()
{
	if (!PalletSensorRenderTarget || !GetWorld()) return;
	if (!(AutoPickupState == EAutoPickupState::Detecting || AutoPickupState == EAutoPickupState::Aligning || AutoPickupState == EAutoPickupState::Inserting)) return;
	VisionProcessElapsed += GetWorld()->GetDeltaSeconds();
	if (VisionProcessElapsed < VisionProcessIntervalSeconds) return;
	VisionProcessElapsed = 0.f;
	++LastVisionFrameNumber; LastVisionProcessTime = GetWorld()->GetTimeSeconds(); LastVisionCandidateCount = -1; bLastVisionHadValidPair = false; OpeningDetection = FOpeningDetection(); VisionCandidates.Reset(); VisionPairDiagnostics.Reset();
	FTextureRenderTargetResource* Resource = PalletSensorRenderTarget->GameThread_GetRenderTargetResource();
	TArray<FColor> Pixels;
	if (!Resource || !Resource->ReadPixels(Pixels) || Pixels.Num() != PalletSensorWidthPx * PalletSensorHeightPx) { OpeningDetection.bValid = false; bLastVisionReadSucceeded = false; LastPixelReadStatus = TEXT("실패"); return; }
	bLastVisionReadSucceeded = true; LastPixelReadStatus = TEXT("성공");
	const int32 W = PalletSensorWidthPx, H = PalletSensorHeightPx, Step = 4, SW = W / Step, SH = H / Step;
	TArray<float> RowLuma; RowLuma.SetNumZeroed(SH);
	for (int32 Y = 0; Y < SH; ++Y) for (int32 X = 0; X < SW; ++X)
	{
		const FColor C = Pixels[(Y * Step) * W + X * Step];
		RowLuma[Y] += (static_cast<float>(C.R) * .2126f + static_cast<float>(C.G) * .7152f + static_cast<float>(C.B) * .0722f) / SW;
	}
	int32 StrongestBoundaryRow = static_cast<int32>(SH * .30f); float StrongestGradient = 0.f;
	for (int32 Y = static_cast<int32>(SH * .20f); Y < static_cast<int32>(SH * .70f); ++Y)
	{
		const float Gradient = FMath::Abs(RowLuma[Y] - RowLuma[Y - 1]); if (Gradient > StrongestGradient) { StrongestGradient = Gradient; StrongestBoundaryRow = Y; }
	}
	const int32 SearchTop = FMath::Clamp(FMath::Max(static_cast<int32>(SH * .30f), StrongestBoundaryRow + 2), 0, static_cast<int32>(SH * .65f));
	LastVisionSearchStartY = SearchTop;
	TArray<uint8> Dark; Dark.SetNumZeroed(SW * SH);
	for (int32 Y = SearchTop; Y < SH * 9 / 10; ++Y) for (int32 X = 0; X < SW; ++X)
	{
		const FColor C = Pixels[(Y * Step) * W + X * Step];
		const int32 Luma = (static_cast<int32>(C.R) * 54 + static_cast<int32>(C.G) * 183 + static_cast<int32>(C.B) * 19) >> 8;
		Dark[Y * SW + X] = Luma < 58 ? 1 : 0;
	}
	VisionMask = Dark; VisionMaskWidth = SW; VisionMaskHeight = SH;
	TArray<uint8> WorkMask = Dark;
	struct FCandidate { FVector2D C, E; int32 Area; bool bTouchesBoundary; }; TArray<FCandidate> Candidates; TArray<int32> Queue;
	for (int32 Seed = 0; Seed < WorkMask.Num(); ++Seed) if (WorkMask[Seed])
	{
		Queue.Reset(); Queue.Add(Seed); WorkMask[Seed] = 0; int32 MinX = SW, MaxX = 0, MinY = SH, MaxY = 0;
		for (int32 I = 0; I < Queue.Num(); ++I) { const int32 P = Queue[I], X = P % SW, Y = P / SW; MinX = FMath::Min(MinX, X); MaxX = FMath::Max(MaxX, X); MinY = FMath::Min(MinY, Y); MaxY = FMath::Max(MaxY, Y);
			for (int32 DY = -1; DY <= 1; ++DY) for (int32 DX = -1; DX <= 1; ++DX) { const int32 NX = X + DX, NY = Y + DY; if (NX >= 0 && NX < SW && NY >= 0 && NY < SH && WorkMask[NY * SW + NX]) { WorkMask[NY * SW + NX] = 0; Queue.Add(NY * SW + NX); } }
		}
		const float BW = (MaxX - MinX + 1) * Step, BH = (MaxY - MinY + 1) * Step;
		const bool bTouchesBoundary = MinX == 0 || MaxX == SW - 1 || MinY <= SearchTop || MaxY >= SH * 9 / 10 - 1;
		if (Queue.Num() >= 16 && BW >= 18.f && BH >= 10.f && BW / BH >= .5f && BW / BH <= 5.f) Candidates.Add({ FVector2D((MinX + MaxX + 1) * Step * .5f, (MinY + MaxY + 1) * Step * .5f), FVector2D(BW * .5f, BH * .5f), Queue.Num(), bTouchesBoundary });
	}
	LastVisionCandidateCount = Candidates.Num(); OpeningDetection.bValid = false; float Best = 0.f; int32 BestA = INDEX_NONE, BestB = INDEX_NONE;
	for (int32 Index = 0; Index < Candidates.Num(); ++Index) VisionCandidates.Add({ Candidates[Index].C, Candidates[Index].E, Candidates[Index].Area, false, Candidates[Index].bTouchesBoundary, Candidates[Index].bTouchesBoundary ? TEXT("검색 경계와 연결됨 — 자기 가림/그림자 의심") : TEXT("쌍 평가 대기") });
	for (int32 A = 0; A < Candidates.Num(); ++A) for (int32 B = A + 1; B < Candidates.Num(); ++B)
	{
		int32 LeftIndex = A, RightIndex = B; FCandidate L = Candidates[A], R = Candidates[B]; if (L.C.X > R.C.X) { Swap(L, R); Swap(LeftIndex, RightIndex); }
		const float Separation = R.C.X - L.C.X, AverageWidth = (L.E.X + R.E.X), AverageHeight = (L.E.Y + R.E.Y);
		const float SizeDifference = FMath::Abs(L.E.X - R.E.X) / FMath::Max(1.f, FMath::Max(L.E.X, R.E.X));
		const float HeightDelta = FMath::Abs(L.C.Y - R.C.Y);
		// The known opening-centre spacing versus opening width is scale invariant.
		// It remains meaningful as the truck approaches, unlike a fixed image fraction.
		const float SpacingToWidth = Separation / FMath::Max(1.f, AverageWidth);
		const float MaxHeightDelta = FMath::Max(12.f, AverageHeight * .75f);
		const bool bSizeOK = SizeDifference <= .45f;
		const bool bLevelOK = HeightDelta <= MaxHeightDelta;
		const bool bSpacingOK = SpacingToWidth >= .80f && SpacingToWidth <= 3.20f;
		const bool bBoundaryOK = !Candidates[LeftIndex].bTouchesBoundary && !Candidates[RightIndex].bTouchesBoundary;
		const float SizeScore = 1.f - SizeDifference, LevelScore = 1.f - HeightDelta / FMath::Max(1.f, MaxHeightDelta), SpacingScore = 1.f - FMath::Abs(SpacingToWidth - 1.67f) / 1.67f;
		const float ExpectedSpacingToWidth = VisionKnownOpeningCenterSpacingCm / FMath::Max(1.f, VisionKnownOpeningWidthCm);
		const float Score = FMath::Clamp((SizeScore + LevelScore + (1.f - FMath::Abs(SpacingToWidth - ExpectedSpacingToWidth) / ExpectedSpacingToWidth)) / 3.f, 0.f, 1.f);
		const bool bConfidenceOK = Score >= MinimumOpeningConfidence;
		const bool bPairOK = bSizeOK && bLevelOK && bSpacingOK && bBoundaryOK && bConfidenceOK;
		const FString Reason = FString::Printf(TEXT("쌍 %d-%d: 폭차 %.0f%% (<=45), 높이차 %.0fpx (<=%.0f), 간격/폭 %.2f (0.80~3.20), 경계 %s, 점수 %.2f (>=%.2f)%s"), LeftIndex + 1, RightIndex + 1, SizeDifference * 100.f, HeightDelta, MaxHeightDelta, SpacingToWidth, bBoundaryOK ? TEXT("정상") : TEXT("접촉"), Score, MinimumOpeningConfidence, bPairOK ? TEXT("") : TEXT(" — 탈락"));
		VisionPairDiagnostics.Add(Reason);
		if (bPairOK && Score > Best) { Best = Score; BestA = LeftIndex; BestB = RightIndex; OpeningDetection.LeftCenter = L.C; OpeningDetection.RightCenter = R.C; OpeningDetection.LeftExtent = L.E; OpeningDetection.RightExtent = R.E; }
	}
	if (Best >= MinimumOpeningConfidence)
	{
		const float Separation = OpeningDetection.RightCenter.X - OpeningDetection.LeftCenter.X;
		const float Focal = W / (2.f * FMath::Tan(FMath::DegreesToRadians(PalletSensorFieldOfViewDeg * .5f)));
		OpeningDetection.bValid = true; OpeningDetection.Confidence = Best; OpeningDetection.TimestampSeconds = GetWorld()->GetTimeSeconds();
		bLastVisionHadValidPair = true;
		OpeningDetection.EstimatedDistanceCm = VisionKnownOpeningCenterSpacingCm * Focal / FMath::Max(1.f, Separation);
		const float CenterX = (OpeningDetection.LeftCenter.X + OpeningDetection.RightCenter.X) * .5f;
		OpeningDetection.EstimatedLateralCm = PalletSensorLateralOffsetFromCenterCm + (CenterX - W * .5f) * OpeningDetection.EstimatedDistanceCm / Focal;
		if (VisionCandidates.IsValidIndex(BestA)) { VisionCandidates[BestA].bSelected = true; VisionCandidates[BestA].Reason = TEXT("최종 삽입구 쌍 선택"); }
		if (VisionCandidates.IsValidIndex(BestB)) { VisionCandidates[BestB].bSelected = true; VisionCandidates[BestB].Reason = TEXT("최종 삽입구 쌍 선택"); }
	}
	else
	{
		for (FVisionCandidateDebug& Candidate : VisionCandidates) Candidate.Reason = VisionPairDiagnostics.IsEmpty() ? TEXT("짝 후보 없음") : TEXT("쌍 조건 탈락 — 아래 쌍 진단 참조");
	}

}

bool AAutomatedForklift::HasPhysicalPalletLift(float& OutPalletRiseCm) const
{
	OutPalletRiseCm = 0.f;
	for (TActorIterator<APallet> It(GetWorld()); It; ++It) { FHitResult Hit; UPrimitiveComponent* Other = nullptr; if ((*It)->GetRecentPhysicsContact(.75f, Hit, Other) && (Other == LeftForkCollision || Other == RightForkCollision)) { OutPalletRiseCm = (*It)->GetActorLocation().Z - AutoLiftPalletStartZ; return OutPalletRiseCm > 2.f; } }
	for (TActorIterator<AWoodPallet> It(GetWorld()); It; ++It) { UPrimitiveComponent* Other = nullptr; if ((*It)->GetRecentForkContact(.75f, Other) && (Other == LeftForkCollision || Other == RightForkCollision)) { OutPalletRiseCm = (*It)->GetActorLocation().Z - AutoLiftPalletStartZ; return OutPalletRiseCm > 2.f; } }
	return false;
}

#endif
bool AAutomatedForklift::HasPhysicalPalletLift(float& OutPalletRiseCm) const
{
	OutPalletRiseCm = 0.f;
	const AActor* Selected = AutoPickupSelectedPallet.Get();
	if (Selected)
	{
		OutPalletRiseCm = Selected->GetActorLocation().Z - AutoLiftPalletStartZ;
		return OutPalletRiseCm > 2.f && IsSupportedPallet(Selected);
	}
	// A task with no identified pallet must never report another pallet's rise
	// as its own completion.
	return false;
#if 0 // legacy unscoped contact checks are retained for merge history only
	for (TActorIterator<APallet> It(GetWorld()); It; ++It)
	{
		FHitResult Hit; UPrimitiveComponent* Other = nullptr;
		if ((*It)->GetRecentPhysicsContact(.75f, Hit, Other) && (Other == LeftForkCollision || Other == RightForkCollision))
		{
			OutPalletRiseCm = (*It)->GetActorLocation().Z - AutoLiftPalletStartZ;
			return OutPalletRiseCm > 2.f;
		}
	}
	for (TActorIterator<AWoodPallet> It(GetWorld()); It; ++It)
	{
		UPrimitiveComponent* Other = nullptr;
		if ((*It)->GetRecentForkContact(.75f, Other) && (Other == LeftForkCollision || Other == RightForkCollision))
		{
			OutPalletRiseCm = (*It)->GetActorLocation().Z - AutoLiftPalletStartZ;
			return OutPalletRiseCm > 2.f;
		}
	}
	return false;
#endif
}
void AAutomatedForklift::UpdateAutoPickup(float DeltaSeconds)
{
	if (AutoPickupState == EAutoPickupState::Idle || AutoPickupState == EAutoPickupState::Stopped || AutoPickupState == EAutoPickupState::Complete || AutoPickupState == EAutoPickupState::Failed) return;

	// Rebuilt every Tick; unlike the manual axis variables these commands cannot
	// be erased by the input system's per-frame zero-valued axis callbacks.
	ClearAutomaticCommands();
	AutoPickupStateElapsed += DeltaSeconds;
	if (AutoPickupState == EAutoPickupState::Detecting && bPickupPrepositionLift)
	{
		if (!AutoPickupSelectedPallet.IsValid()) { bPickupPrepositionLift = false; CancelAutoPickup(TEXT("예비 높이 조절 중 선택 대상이 사라졌습니다"), true); return; }
		const float Error = PickupPrepositionLiftTarget - LiftCm;
		if (FMath::Abs(Error) <= .5f)
		{
			bPickupPrepositionLift = false; AutoPickupStateElapsed = 0.f;
			OpeningStableFrames = 0; LastStableOpeningVisionFrame = -1; OpeningDetection = FOpeningDetection();
			LastTrackedOpeningDetection = FOpeningDetection(); LastTrackedOpeningTime = -BIG_NUMBER; LockedTargetMissFrames = 0;
			bSavedLastValidVisionArtifact = bSavedFirstVisionFailureArtifact = false;
			UE_LOG(LogTemp, Warning, TEXT("[R16HD_PICKUP_PREHEIGHT] reached attempt=%d lift=%.2f target=%.2f; waiting for fresh RGB-D"), AutoPickupAttemptId, LiftCm, PickupPrepositionLiftTarget);
			// Discard frames taken while the camera was travelling vertically.
			LastProcessedSensorFrameId = SensorFrameId;
			return;
		}
		else
		{
			if (FMath::Abs(LiftCm - PickupPrepositionLastLift) >= .25f) { PickupPrepositionLastLift = LiftCm; PickupPrepositionLastProgressTime = GetWorld()->GetTimeSeconds(); }
			if (GetWorld()->GetTimeSeconds() - PickupPrepositionLastProgressTime > 3.f) { bPickupPrepositionLift = false; CancelAutoPickup(TEXT("예비 높이 조절 중 리프트가 움직이지 않습니다: 충돌 또는 행정 확인"), true); return; }
			const float Rate = Error > 0.f ? Motion.UnloadedLiftSpeedCmPerSec : Motion.UnloadedLowerSpeedCmPerSec;
			AutoLiftInput = FMath::Clamp(Error / FMath::Max(1.f, Rate * DeltaSeconds), -.4f, .4f);
			AutoPickupStateElapsed = 0.f;
			AutoPickupStatus = FString::Printf(TEXT("선반 촬영 높이 조절 %.1f / %.1fcm"), LiftCm, PickupPrepositionLiftTarget);
			return;
		}
	}
	if (LeftForkCollision && RightForkCollision && GetWorld() &&
		(AutoPickupState == EAutoPickupState::Approaching || AutoPickupState == EAutoPickupState::Aligning || AutoPickupState == EAutoPickupState::Inserting))
	{
		const FVector Origin = (LeftForkCollision->GetComponentLocation() + RightForkCollision->GetComponentLocation()) * .5f;
		const FVector End = Origin + GetActorForwardVector() * 300.f;
		FHitResult LaserHit;
		FCollisionQueryParams Params(SCENE_QUERY_STAT(AutoPickupCenterGuide), false, this);
		const bool bHit = GetWorld()->LineTraceSingleByChannel(LaserHit, Origin, End, ECC_Visibility, Params);
		DrawDebugLine(GetWorld(), Origin, bHit ? LaserHit.ImpactPoint : End, FColor::Cyan, false, 0.f, 0, 1.5f);
	}
	bool bFresh = OpeningDetection.bValid && OpeningDetection.bControlEligible && GetWorld()->GetTimeSeconds() - OpeningDetection.TimestampSeconds <= VisionMaximumFrameAgeSeconds;
	if (bFresh && AutoPickupSelectedPallet.IsValid() && ForkCarriage)
	{
		// Association only: the selected actor identifies the intended pallet;
		// the fork control geometry still comes from the RGB-D observation.
		FVector TargetCenter, TargetExtent;
		AutoPickupSelectedPallet->GetActorBounds(true, TargetCenter, TargetExtent);
		const FVector ObservedWorld = ForkCarriage->GetComponentTransform().TransformPosition(OpeningDetection.OpeningCenterInForkCm);
		const FBox AssociationBox(TargetCenter - TargetExtent - FVector(30.f), TargetCenter + TargetExtent + FVector(30.f));
		if (!AssociationBox.IsInsideOrOn(ObservedWorld))
		{
			bFresh = false;
			AutoPickupStatus = TEXT("RGB-D observation does not match selected pallet; holding");
		}
	}
	FOpeningDetection LockedOdometryPrediction;
	// An odometry prediction does not prove that the selected pallet is still
	// present or that its openings remain clear.  Preserve it for ROI prediction
	// only; approach and alignment require a fresh RGB-D observation.
	const bool bUsingLockedOdometry = false;
	const FOpeningDetection& ControlDetection = bFresh ? OpeningDetection : LockedOdometryPrediction;
	const bool bHasControlGeometry = bFresh || bUsingLockedOdometry;
	const bool bObservationRequired = AutoPickupState == EAutoPickupState::Approaching || AutoPickupState == EAutoPickupState::Aligning;
	if (bObservationRequired)
	{
		const float Now = GetWorld()->GetTimeSeconds();
		if (!bFresh && TrackingRecoveryStartTime <= -BIG_NUMBER * .5f)
		{
			TrackingRecoveryStartTime = Now;
			TrackingRecoveryStableFrames = 0;
			TrackingRecoveryLastAnalysisFrame = LastVisionFrameNumber;
			TrackingRecoveryRecentObservations = 0;
			UE_LOG(LogTemp, Warning, TEXT("[R16HD_RECOVERY] lost attempt=%d target=%d state=%s sensor=%d analysis=%d time=%.3f lastValid=%.3f reason=%s"), AutoPickupAttemptId, LockedTargetId, *AutoPickupStateToString(AutoPickupState), LastProcessedSensorFrameId, LastVisionFrameNumber, Now, LastTrackedOpeningTime, *LastVisionFailureReason);
		}
		if (TrackingRecoveryStartTime > -BIG_NUMBER * .5f)
		{
			const float RecoveryAge = FMath::Max(0.f, Now - TrackingRecoveryStartTime);
			const float TotalRecoveryAge = TrackingRecoveryAccumulatedSeconds + RecoveryAge;
			if (RecoveryAge >= TrackingRecoveryTimeoutSeconds || TotalRecoveryAge >= TrackingRecoveryTotalTimeoutSeconds)
			{
				UE_LOG(LogTemp, Warning, TEXT("[R16HD_RECOVERY] timeout attempt=%d target=%d sensor=%d analysis=%d elapsed=%.3f total=%.3f stable=%d lastValidAge=%.3f"), AutoPickupAttemptId, LockedTargetId, LastProcessedSensorFrameId, LastVisionFrameNumber, RecoveryAge, TotalRecoveryAge, TrackingRecoveryStableFrames, LastTrackedOpeningTime > -BIG_NUMBER*.5f ? Now - LastTrackedOpeningTime : -1.f);
				if (AutoPickupRecoveryBackoutAttempts < 20 && AutoPickupSelectedPallet.IsValid() && LockedTargetId > 0)
				{
					++AutoPickupRecoveryBackoutAttempts;
					TrackingRecoveryAccumulatedSeconds = 0.f;
					TrackingRecoveryStartTime = -BIG_NUMBER;
					TrackingRecoveryStableFrames = 0; TrackingRecoveryLastAnalysisFrame = -1; TrackingRecoveryRecentObservations = 0;
					bDetectionBackoutAttempted = bDetectionBackoutReacquiringLockedTarget = true;
					BeginDetectionSearchMovement(AutoPickupRecoveryBackoutAttempts);
					OpeningStableFrames = 0; LastStableOpeningVisionFrame = -1;
					UE_LOG(LogTemp, Warning, TEXT("[R16HD_DETECT_BACKOUT] recovery attempt=%d target=%d retry=%d/20 moving=%d max=%.1fcm"), AutoPickupAttemptId, LockedTargetId, AutoPickupRecoveryBackoutAttempts, bDetectionBackoutActive, DetectionBackoutTargetCm);
					SetAutoPickupState(EAutoPickupState::Detecting, TEXT("동일 목표 관측 상실 — 후방 확인 후 짧게 후진·재탐색"));
					return;
				}
				CancelAutoPickup(TEXT("관측 복구 시간 초과: 같은 목표의 연속 RGB-D 관측 부족"), true);
				return;
			}
			if (TrackingRecoveryLastAnalysisFrame != LastVisionFrameNumber)
			{
				TrackingRecoveryLastAnalysisFrame = LastVisionFrameNumber;
				TrackingRecoveryRecentObservations = ((TrackingRecoveryRecentObservations << 1) | (bFresh ? 1 : 0)) & 0xffff;
				TrackingRecoveryStableFrames = 0;
				for (int32 Bit = 0; Bit < 16; ++Bit) TrackingRecoveryStableFrames += (TrackingRecoveryRecentObservations >> Bit) & 1;
				UE_LOG(LogTemp, Log, TEXT("[R16HD_RECOVERY] candidate attempt=%d target=%d sensor=%d analysis=%d elapsed=%.3f valid=%d/16 fresh=%d"), AutoPickupAttemptId, LockedTargetId, LastProcessedSensorFrameId, LastVisionFrameNumber, RecoveryAge, TrackingRecoveryStableFrames, bFresh);
			}
			if (!bFresh || TrackingRecoveryStableFrames < 3)
			{
				AutoPickupStatus = FString::Printf(TEXT("관측 복구 %.1f/%.1fs (누적 %.1f/%.1fs), 최근 16프레임 동일 목표 %d/3; %s"), RecoveryAge, TrackingRecoveryTimeoutSeconds, TotalRecoveryAge, TrackingRecoveryTotalTimeoutSeconds, TrackingRecoveryStableFrames, bFresh ? TEXT("확인 중") : *LastVisionFailureReason);
				return;
			}
			UE_LOG(LogTemp, Warning, TEXT("[R16HD_RECOVERY] reacquired attempt=%d target=%d sensor=%d analysis=%d elapsed=%.3f stable=%d"), AutoPickupAttemptId, LockedTargetId, LastProcessedSensorFrameId, LastVisionFrameNumber, RecoveryAge, TrackingRecoveryStableFrames);
			TrackingRecoveryAccumulatedSeconds = TotalRecoveryAge;
			TrackingRecoveryStartTime = -BIG_NUMBER;
			TrackingRecoveryStableFrames = 0;
			TrackingRecoveryLastAnalysisFrame = -1;
			TrackingRecoveryRecentObservations = 0;
		}
	}
	if (AutoPickupState == EAutoPickupState::Detecting)
	{
		if (!bFresh && !bDetectionBackoutAttempted && AutoPickupStateElapsed >= 2.f && AutoPickupSelectedPallet.IsValid() && bDepthFrameValid && DepthFrameId == LastProcessedSensorFrameId && GetWorld()->GetTimeSeconds() - DepthFrameTimestampSeconds <= VisionMaximumFrameAgeSeconds)
		{
			const int32 CentreIndex = (PalletSensorHeightPx / 2) * PalletSensorWidthPx + PalletSensorWidthPx / 2;
			if (LatestDepthCm.IsValidIndex(CentreIndex))
			{
				const float D = LatestDepthCm[CentreIndex];
				FVector Centre, Extent; AutoPickupSelectedPallet->GetActorBounds(true, Centre, Extent);
				const FVector DepthPoint = DepthFrameCameraTransform.TransformPosition(FVector(D, 0.f, 0.f));
				if (FMath::IsFinite(D) && D >= DepthMinimumCm && D <= 180.f && FBox(Centre-Extent-FVector(30.f), Centre+Extent+FVector(30.f)).IsInsideOrOn(DepthPoint))
				{
					bDetectionBackoutAttempted = true; BeginDetectionSearchMovement(1); AutoPickupStateElapsed = 0.f;
					TrackingRecoveryRecentObservations = 0; TrackingRecoveryLastAnalysisFrame = LastVisionFrameNumber; TrackingRecoveryStableFrames = 0;
					UE_LOG(LogTemp, Warning, TEXT("[R16HD_DETECT_BACKOUT] start attempt=%d target=%s depth=%.1fcm capture=%d limit=%.1fcm"), AutoPickupAttemptId, *GetNameSafe(AutoPickupSelectedPallet.Get()), D, DepthFrameId, DetectionBackoutTargetCm);
				}
			}
		}
		if (bDetectionBackoutActive)
		{
			const float Travel = FMath::Max(0.f, FVector::DotProduct(GetActorLocation()-DetectionBackoutStart, DetectionBackoutForward) * (bDetectionSearchForward ? 1.f : -1.f));
			if (TrackingRecoveryLastAnalysisFrame != LastVisionFrameNumber)
			{
				TrackingRecoveryLastAnalysisFrame = LastVisionFrameNumber;
				TrackingRecoveryRecentObservations = ((TrackingRecoveryRecentObservations << 1) | (bFresh ? 1 : 0)) & 0xffff;
				TrackingRecoveryStableFrames = 0;
				for (int32 Bit=0; Bit<16; ++Bit) TrackingRecoveryStableFrames += (TrackingRecoveryRecentObservations >> Bit) & 1;
			}
			const float MinimumRecoveryTravel = (bDetectionBackoutReacquiringLockedTarget || InitialOpeningSearchBackouts > 0) ? FMath::Min(10.f, DetectionBackoutTargetCm) : 0.f;
			if ((bFresh && TrackingRecoveryStableFrames >= 3 && Travel >= MinimumRecoveryTravel) || Travel >= DetectionBackoutTargetCm)
			{
				bDetectionBackoutActive = false; AutoPickupStateElapsed = 0.f;
				UE_LOG(LogTemp, Warning, TEXT("[R16HD_DETECT_BACKOUT] stop attempt=%d travel=%.1f fresh=%d stable=%d/16"), AutoPickupAttemptId, Travel, bFresh, TrackingRecoveryStableFrames);
			}
			else
			{
				if (bFresh && Travel >= MinimumRecoveryTravel) { AutoPickupStatus = FString::Printf(TEXT("후진 일시 정지: 동일 목표 확인 %d/3"), TrackingRecoveryStableFrames); return; }
				if (!NavigationSensor || !NavigationSensor->bScanEnabled || GetWorld()->GetTimeSeconds()-NavigationSensor->GetLatestScan().TimestampSeconds > NavigationSensor->GetScanTimeout() || DeltaSeconds > .15f)
				{ AutoPickupStatus = TEXT("후진 탐색 대기: LiDAR 또는 프레임 갱신 필요"); if (AutoPickupStateElapsed > 8.f) CancelAutoPickup(TEXT("후진 탐색 중 LiDAR 또는 프레임 갱신 실패"), true); return; }
				if (!AutoPickupSelectedPallet.IsValid() || FVector::Dist2D(AutoPickupSelectedPallet->GetActorLocation(), DetectionSearchTargetAnchor) > 10.f)
				{ CancelAutoPickup(TEXT("재탐색 중 선택한 팔레트가 이동했거나 사라짐"), true); return; }
				const float Sign = bDetectionSearchForward ? 1.f : -1.f;
				const FVector Step = DetectionBackoutForward * Sign * FMath::Min(2.f, DetectionBackoutTargetCm-Travel);
				const float NextRadius = FVector::Dist2D(GetActorLocation() + Step, DetectionSearchTargetAnchor);
				const float InitialRadius = FVector::Dist2D(DetectionSearchOrigin, DetectionSearchTargetAnchor);
				if (NextRadius > DetectionSearchMaxRadiusCm || (bDetectionSearchForward && NextRadius < InitialRadius - 1.f))
				{ bDetectionBackoutActive = false; AutoPickupStateElapsed = 0.f; AutoPickupStatus = TEXT("재탐색 이동 범위 도달 — 위치 변경 후 재확인"); return; }
				FHitResult Hit; const FVector ReverseDelta = Step;
				bool bBlocked = SweepForkliftBody(ReverseDelta, TEXT("detection search body"), Hit);
				for (UBoxComponent* Part : {LeftSupportLegCollision.Get(), RightSupportLegCollision.Get(), LeftMastRailCollision.Get(), RightMastRailCollision.Get(), MastTopCrossbarCollision.Get(), LeftForkCollision.Get(), RightForkCollision.Get()})
					if (!bBlocked && Part) bBlocked = SweepForkliftPart(Part, ReverseDelta, TEXT("detection backout part"), Hit) || SweepForkPartAgainstFixedObstacle(Part, ReverseDelta, TEXT("detection backout fixed"), Hit);
				const float SearchMoveTimeout = DetectionBackoutTargetCm / 8.f + 5.f;
				if (bBlocked || AutoPickupStateElapsed > SearchMoveTimeout) { CancelAutoPickup(bBlocked ? TEXT("구멍 탐색 후진 중 장애물") : TEXT("구멍 탐색 후진 정체"), true); return; }
				AutoDriveInput = Sign * FMath::Min(8.f, (DetectionBackoutTargetCm-Travel)/FMath::Max(.001f, DeltaSeconds)) / FMath::Max(1.f, bDetectionSearchForward ? Motion.ForwardSpeedCmPerSec : Motion.ReverseSpeedCmPerSec);
				if (LockedTargetId == 0 && InitialOpeningSearchBackouts > 0)
				{
					const float Turned = FMath::FindDeltaAngleDegrees(InitialSearchYawStartDeg, GetActorRotation().Yaw);
					const float RemainingYaw = InitialSearchYawOffsetDeg - Turned;
					const float YawRate = FMath::Clamp(RemainingYaw * 1.5f, -2.f, 2.f);
					if (FMath::Abs(RemainingYaw) > .15f && !WouldForkRotationHitFixedObstacle(YawRate * DeltaSeconds))
						AutoSteerInput = YawRate / FMath::Max(1.f, Motion.SteeringRateDegPerSec);
				}
				AutoPickupStatus = FString::Printf(TEXT("구멍 시야 확보 %s %.1f/%.1fcm (목표 반경 %.0fcm)"), bDetectionSearchForward ? TEXT("복귀") : TEXT("후진"), Travel, DetectionBackoutTargetCm, DetectionSearchMaxRadiusCm);
				return;
			}
		}
		if (bFresh) { if (LastStableOpeningVisionFrame != LastVisionFrameNumber) { ++OpeningStableFrames; LastStableOpeningVisionFrame = LastVisionFrameNumber; } } else { OpeningStableFrames = 0; LastStableOpeningVisionFrame = -1; }
		AutoPickupStatus = !OpeningDetection.bValid ? FString::Printf(TEXT("RGB 삽입구 후보 %d개 — 유효한 쌍 없음"), LastVisionCandidateCount) : (!OpeningDetection.bDepthValid ? FString::Printf(TEXT("RGB 쌍은 확인됨 — Depth 대기/실패: %s"), *LastDepthReadStatus) : FString::Printf(TEXT("삽입구 쌍 확인 — 서로 다른 프레임 안정 %d/3"), OpeningStableFrames));
		if (OpeningStableFrames >= 3) { LockedOpeningDetection = OpeningDetection; bPreApproachHeightAlignment = true; SetAutoPickupState(EAutoPickupState::Aligning, TEXT("안정 RGB-D 쌍 잠금 — 차체 정지 상태에서 포크 높이·좌우 사전 정렬")); bDetectionBackoutReacquiringLockedTarget = false; }
		else if (AutoPickupStateElapsed > 5.f)
		{
			if (bDetectionBackoutReacquiringLockedTarget && AutoPickupRecoveryBackoutAttempts < 20 && AutoPickupSelectedPallet.IsValid())
			{
				++AutoPickupRecoveryBackoutAttempts; BeginDetectionSearchMovement(AutoPickupRecoveryBackoutAttempts); AutoPickupStateElapsed = 0.f;
				TrackingRecoveryRecentObservations = 0; TrackingRecoveryLastAnalysisFrame = LastVisionFrameNumber; TrackingRecoveryStableFrames = 0;
				UE_LOG(LogTemp, Warning, TEXT("[R16HD_DETECT_BACKOUT] recovery attempt=%d target=%d retry=%d/20 moving=%d max=%.1fcm"), AutoPickupAttemptId, LockedTargetId, AutoPickupRecoveryBackoutAttempts, bDetectionBackoutActive, DetectionBackoutTargetCm);
			}
			else if (LockedTargetId == 0 && InitialOpeningSearchBackouts < 20)
			{
				++InitialOpeningSearchBackouts; bDetectionBackoutAttempted = true; BeginDetectionSearchMovement(InitialOpeningSearchBackouts); AutoPickupStateElapsed = 0.f;
				InitialSearchYawStartDeg = GetActorRotation().Yaw; InitialSearchYawOffsetDeg = InitialOpeningSearchBackouts == 1 ? 3.f : -6.f;
				TrackingRecoveryRecentObservations = 0; TrackingRecoveryLastAnalysisFrame = LastVisionFrameNumber; TrackingRecoveryStableFrames = 0;
				OpeningStableFrames = 0; LastStableOpeningVisionFrame = -1;
				UE_LOG(LogTemp, Warning, TEXT("[R16HD_INITIAL_SEARCH] attempt=%d target=%s retry=%d/20 moving=%d backout=%.1fcm yawOffset=%.1fdeg"), AutoPickupAttemptId, *GetNameSafe(AutoPickupSelectedPallet.Get()), InitialOpeningSearchBackouts, bDetectionBackoutActive, DetectionBackoutTargetCm, InitialSearchYawOffsetDeg);
			}
			else CancelAutoPickup(OpeningDetection.bValid && !OpeningDetection.bDepthValid ? TEXT("RGB 쌍은 있으나 유효한 SceneDepth가 없음 — 자동 제어 보류") : TEXT("후진 재탐색 후에도 유효한 두 삽입구를 찾지 못함"), true);
		}
		return;
	}
	if (AutoPickupState == EAutoPickupState::Approaching)
	{
		if (bFresh && bResumeAlignmentAfterTracking)
		{
			bResumeAlignmentAfterTracking = false;
			SetAutoPickupState(EAutoPickupState::Aligning, TEXT("fresh RGB-D target reacquired; resume fork alignment"));
			return;
		}
		const float RawLateral = ControlDetection.EstimatedLateralCm;
		// Never let an old, opposite-side measurement steer the vehicle.  A large
		// discontinuity is a target/measurement event and resets the filter rather
		// than making its delayed value cross zero on a later frame.
		if (AutoPickupStateElapsed < .15f || FMath::Abs(RawLateral-FilteredApproachLateralCm)>10.f || RawLateral*FilteredApproachLateralCm<0.f && FMath::Abs(RawLateral)>3.f) FilteredApproachLateralCm = RawLateral;
		else FilteredApproachLateralCm = FMath::Lerp(FilteredApproachLateralCm, RawLateral, .35f);
		float ForkTipRemaining, RemainingAdvance, ReachRemaining, ChassisAdvance, ForkLateralError, ForkLiftCorrection;
		if (!ComputeAutoInsertionGeometry(ControlDetection, ForkTipRemaining, RemainingAdvance, ReachRemaining, ChassisAdvance, ForkLateralError, ForkLiftCorrection))
		{
			CancelAutoPickup(TEXT("접근 기하 계산 실패 — 현재 ForkCarriage RGB-D 좌표 미측정"), true); return;
		}
		// R/F stays where the operator left it.  Approach only closes the safe
		// fork-tip-to-front gap; the later insertion state advances the chassis
		// through the separately verified physical insertion depth.
		AutoRequiredForkAdvanceCm = RemainingAdvance;
		AutoChassisAdvanceNeededCm = FMath::Max(0.f, ForkTipRemaining - AutoApproachForkTipClearanceCm);
		AutoApproachRequiredTravelCm = AutoChassisAdvanceNeededCm;
		LastAutoCameraDistanceCm = ControlDetection.EstimatedDistanceCm;
		LastAutoForkTipRemainingCm = ForkTipRemaining;
		LastAutoApproachTravelCm = FVector::DotProduct(GetActorLocation() - AutoApproachStartLocation, AutoApproachStartForward);
		const float DirectionErrorDeg = FMath::Abs(FMath::RadiansToDegrees(ControlDetection.FrontYawErrorRad));
		const bool bDirectionNeedsChassis = DirectionErrorDeg > AutoDirectionToleranceDeg;
		// The insertion plan already contains the fork-tip gap plus insertion
		// depth. Once chassis heading is acceptable and the remaining lateral
		// offset is physically reachable by side shift, stop steering and verify
		// the fork alignment and the whole straight path immediately.
		const bool bWithinForkRange = FMath::Abs(ForkLateralError) <= Dimensions.ForkSideShiftCm;
		if (bWithinForkRange && !bDirectionNeedsChassis)
		{
			AutoDriveInput = AutoSteerInput = 0.f;
			UE_LOG(LogTemp, Warning, TEXT("[R16HD_AUTO_APPROACH] aligned-for-fork capture=%d analysis=%d lateral=%.2f yaw=%.2f tipGap=%.2f; stop steering and verify straight insertion"), LastProcessedSensorFrameId, LastVisionFrameNumber, ForkLateralError, DirectionErrorDeg, ForkTipRemaining);
			SetAutoPickupState(EAutoPickupState::Aligning, TEXT("차체 방향·좌우 범위 확인 — 정지 후 포크 정렬 및 직선 경로 검증"));
			return;
		}
		// Movement beyond this plan means either the observation changed or a
		// physical obstacle/sweep prevented the predicted approach.  Stop rather
		// than converting the old 14 cm fixed target into an overrun.
		// A fresh RGB-D observation can require a genuine replan (for example
		// after direction correction), but only then do we rebase the travel
		// origin/budget.  Cumulative travel is never compared with a decreasing
		// "current remaining" distance.
		if (bFresh && AutoChassisAdvanceNeededCm > FMath::Max(5.f, AutoApproachTravelBudgetCm - LastAutoApproachTravelCm))
		{
			AutoApproachStartLocation = GetActorLocation(); AutoApproachStartForward = GetActorForwardVector();
			AutoApproachPlannedTravelCm = AutoChassisAdvanceNeededCm; AutoApproachTravelBudgetCm = AutoApproachPlannedTravelCm + 35.f;
			LastAutoApproachTravelCm = 0.f; ++AutoApproachReplanCount;
			UE_LOG(LogTemp, Warning, TEXT("[R16HD_AUTO_APPROACH] replan=%d remaining=%.1fcm reason=fresh RGB-D geometry changed"), AutoApproachReplanCount, AutoChassisAdvanceNeededCm);
		}
		const float VerifiedInsertionDepthCm = FMath::Max(AutoRequiredInsertionCm, Dimensions.ForkLengthCm - 10.f);
		if (ForkTipRemaining < -VerifiedInsertionDepthCm || LastAutoApproachTravelCm > AutoApproachTravelBudgetCm)
		{
			CancelAutoPickup(TEXT("접근 계획 범위 초과 — 포크끝/리치/삽입량 재측정 필요"), true); return;
		}
		if (FMath::Abs(FilteredApproachLateralCm) <= AutoApproachLateralDeadbandCm) bApproachSteeringInDeadband = true;
		else if (FMath::Abs(FilteredApproachLateralCm) >= AutoApproachLateralHysteresisCm) bApproachSteeringInDeadband = false;
		const float TravelDelta = LastAutoApproachTravelCm - LastAutoApproachTravelForHeadingCm;
		// This is a diagnostic image-motion slope, not pallet-heading estimation:
		// camera yaw and perspective both affect it.  It is deliberately excluded
		// from the steering command until a true orientation measurement exists.
		if (TravelDelta > 10.f) { AutoApproachHeadingErrorRad = FMath::Atan2(FilteredApproachLateralCm - PreviousApproachLateralCm, TravelDelta); PreviousApproachLateralCm = FilteredApproachLateralCm; LastAutoApproachTravelForHeadingCm = LastAutoApproachTravelCm; }
		const float LateralSteer = bApproachSteeringInDeadband ? 0.f : FilteredApproachLateralCm * AutoApproachLateralSteerGain;
		// A verified straight target stays straight: yaw noise below the same
		// alignment tolerance cannot accumulate a steering command.
		const float HeadingSteer = ControlDetection.bDepthValid && DirectionErrorDeg > AutoDirectionToleranceDeg ? FMath::Clamp(-ControlDetection.FrontYawErrorRad * AutoApproachHeadingSteerGain, -.12f, .12f) : 0.f;
		const bool bTurnInPlace = bDirectionNeedsChassis && bWithinForkRange;
		const float DesiredSteer = bAutoApproachStraightDiagnostic ? 0.f : FMath::Clamp(bTurnInPlace ? HeadingSteer : LateralSteer + HeadingSteer, -AutoApproachMaximumSteer, AutoApproachMaximumSteer);
		AutoSteerInput = FMath::FInterpConstantTo(LastAppliedSteerInput, DesiredSteer, DeltaSeconds, AutoApproachSteerRatePerSecond);
		const float NearScale = FMath::Clamp(AutoChassisAdvanceNeededCm / 90.f, .25f, 1.f);
		const float SpeedScale = AutoApproachMaximumSpeedCmPerSec / FMath::Max(1.f, Motion.ForwardSpeedCmPerSec);
		AutoDriveInput = bTurnInPlace ? 5.f / FMath::Max(1.f, Motion.ForwardSpeedCmPerSec) : FMath::Min(AutoApproachSpeedScale * NearScale, SpeedScale);
		const float Now = GetWorld()->GetTimeSeconds();
		if (ControlDetection.EstimatedDistanceCm < AutoApproachLastProgressDistanceCm - 4.f) { AutoApproachLastProgressDistanceCm = ControlDetection.EstimatedDistanceCm; AutoApproachLastProgressTime = Now; }
		// At the capped 5 cm/s command the drivetrain needs more than a single
		// tick window to overcome acceleration/static friction.  Treat only a
		// sustained lack of measured chassis travel as a blocked approach.
		bLastAutoApproachBlocked = AutoPickupStateElapsed > 3.0f && LastAutoApproachTravelCm < .5f;
		AutoPickupStatus = FString::Printf(TEXT("접근 중 — %s 필요 포크전진 %.0fcm, R/F 잔여 %.0fcm, 차체 추가 %.0fcm, 방향 %.1fdeg"), bUsingLockedOdometry ? TEXT("잠금 목표 오도메트리") : TEXT("실측"), AutoRequiredForkAdvanceCm, ReachRemaining, AutoChassisAdvanceNeededCm, DirectionErrorDeg);
		UE_LOG(LogTemp, Log, TEXT("[R16HD_AUTO_APPROACH] source=%s rawLat=%.2f filteredLat=%.2f heading=%.3frad lateralCmd=%.3f headingCmd=%.3f steer=%.3f yaw=%.3f travel=%.1f dist=%.1f"), bUsingLockedOdometry ? TEXT("locked-odometry") : TEXT("fresh-rgbd"), RawLateral, FilteredApproachLateralCm, AutoApproachHeadingErrorRad, LateralSteer, HeadingSteer, AutoSteerInput, LastAutoYawDeltaDeg, LastAutoApproachTravelCm, ControlDetection.EstimatedDistanceCm);
		// A locked target is expressed again in the *current* ForkCarriage frame
		// every control tick.  Therefore this fork-tip gap is the single approach
		// distance source.  Do not fail merely because a new RGB-D pair was not
		// produced while the chassis is deliberately moving at <= 5 cm/s.
		if (LastApproachDistanceLogSensorFrameId != SensorFrameId)
		{
			LastApproachDistanceLogSensorFrameId = SensorFrameId;
			const FString RawDepthText = bFresh ? FString::Printf(TEXT("%.2f"), OpeningDetection.FrontOpticalDepthCm) : TEXT("not-refreshed");
			UE_LOG(LogTemp, Log, TEXT("[R16HD_AUTO_APPROACH_DISTANCE] source=%s controlTick=%llu sensorFrame=%d actualTravel=%.2fcm planBudget=%.2fcm forkTipToFront=%.2fcm sensorX=%.2fcm rawDepth=%s"), bUsingLockedOdometry ? TEXT("locked-odometry") : TEXT("fresh-rgbd"), static_cast<uint64>(GFrameCounter), SensorFrameId, LastAutoApproachTravelCm, AutoApproachTravelBudgetCm, ForkTipRemaining, ControlDetection.EstimatedDistanceCm, *RawDepthText);
		}
		if (bLastAutoApproachBlocked) CancelAutoPickup(TEXT("접근 명령은 적용됐으나 차체가 이동하지 않음 — Sweep/충돌 로그 확인 필요"), true);
		else if (LastAutoApproachTravelCm > AutoApproachTravelBudgetCm)
			CancelAutoPickup(TEXT("잠금 목표의 포크 전방 거리를 넘어 차체가 계획 범위를 초과함"), true);
		return;
	}
	if (AutoPickupState == EAutoPickupState::Aligning)
	{
		if (!bHasControlGeometry) { CancelAutoPickup(TEXT("정렬 중 현재 RGB-D 측정 상실 — 오래된 구멍 좌표로 포크를 움직이지 않음"), true); return; }
		const float DirectionErrorDeg = FMath::Abs(FMath::RadiansToDegrees(ControlDetection.FrontYawErrorRad));
		const float UsableOpeningWidth = VisionKnownOpeningWidthCm - 2.f * AutoForkOpeningSideClearanceCm;
		if (Dimensions.ForkWidthCm > UsableOpeningWidth) { CancelAutoPickup(FString::Printf(TEXT("포크 폭 %.1fcm이 입구 유효폭 %.1fcm보다 큼"), Dimensions.ForkWidthCm, UsableOpeningWidth), true); return; }
		float ForkTipToFront, RemainingAdvance, ReachRemaining, ChassisAdvance, LateralError, LiftCorrection;
		if (!ComputeAutoInsertionGeometry(ControlDetection, ForkTipToFront, RemainingAdvance, ReachRemaining, ChassisAdvance, LateralError, LiftCorrection))
		{
			CancelAutoPickup(TEXT("정렬 기하 계산 실패 — 현재 ForkCarriage 좌표 미측정"), true); return;
		}
		LastAlignmentLateralErrorCm = LateralError; LastAlignmentLiftCorrectionCm = LiftCorrection;
		// One geometry path is used for both the displayed feasible interval and
		// the actuator-stroke decision.  The camera rides with ForkCarriage, so
		// camera-local height must never be compared directly with lift stroke.
		if (!ComputeOpeningHeightAlignment(ControlDetection, LastAllowedForkTopMinCm, LastAllowedForkTopMaxCm, LastForkTopLocalCm, LastHeightTargetLiftCm))
		{
			SetAutoPickupState(EAutoPickupState::Approaching, TEXT("opening height not measured; hold and reacquire"));
			return;
		}
		LastMeasuredOpeningBottomCm = LastAllowedForkTopMinCm - AutoForkOpeningBottomClearanceCm - Dimensions.ForkThicknessCm;
		LastMeasuredOpeningTopCm = LastAllowedForkTopMaxCm + AutoForkOpeningBottomClearanceCm;
		// A capture cycle can advance while control is using the same locked
		// world target.  Log only a genuinely new RGB-D observation, not each
		// odometry-control tick.
		const bool bNewHeightSensorDecision = bFresh && LastHeightDecisionSensorFrameId != LastProcessedSensorFrameId;
		if (bNewHeightSensorDecision)
		{
			LastHeightDecisionSensorFrameId = LastProcessedSensorFrameId;
			UE_LOG(LogTemp, Log, TEXT("[R16HD_HEIGHT] controlTick=%llu sensorFrame=%d attempt=%d target=%d forkTopLocal=%.2f allowed=%.2f..%.2f currentLift=%.2f targetLift=%.2f"), static_cast<uint64>(GFrameCounter), SensorFrameId, AutoPickupAttemptId, LockedTargetId, LastForkTopLocalCm, LastAllowedForkTopMinCm, LastAllowedForkTopMaxCm, LiftCm, LastHeightTargetLiftCm);
		}
		if (LastAllowedForkTopMinCm > LastAllowedForkTopMaxCm)
		{
			if (LastStableAlignmentVisionFrame != LastVisionFrameNumber) { ++InvalidHeightRangeVisionFrames; LastStableAlignmentVisionFrame=LastVisionFrameNumber; }
			AutoPickupStatus=FString::Printf(TEXT("입구 높이 범위 역전 재측정 %d/3 — 하단 %.1f 상단 %.1f, 포크/여유 필요 %.1f"),InvalidHeightRangeVisionFrames,LastMeasuredOpeningBottomCm,LastMeasuredOpeningTopCm,Dimensions.ForkThicknessCm+2.f*AutoForkOpeningBottomClearanceCm);
			if (InvalidHeightRangeVisionFrames >= 3) CancelAutoPickup(TEXT("서로 다른 RGB-D 프레임 3개에서 삽입구 높이가 포크 두께와 여유를 수용하지 못함"), true);
			return;
		}
		InvalidHeightRangeVisionFrames=0;
		const bool bTargetLiftOutsideStroke = LastHeightTargetLiftCm < -AutoVerticalToleranceCm || LastHeightTargetLiftCm > RequiredLiftStrokeCm + AutoVerticalToleranceCm;
		if (bTargetLiftOutsideStroke)
		{
			if (LastStableAlignmentVisionFrame != LastVisionFrameNumber) { ++InvalidHeightRangeVisionFrames; LastStableAlignmentVisionFrame=LastVisionFrameNumber; }
			const float LeftHeight = ControlDetection.LeftMeasuredOpeningHeightCm > 1.f ? ControlDetection.LeftMeasuredOpeningHeightCm : ControlDetection.MeasuredOpeningHeightCm;
			const float RightHeight = ControlDetection.RightMeasuredOpeningHeightCm > 1.f ? ControlDetection.RightMeasuredOpeningHeightCm : ControlDetection.MeasuredOpeningHeightCm;
			if (bNewHeightSensorDecision) UE_LOG(LogTemp, Warning, TEXT("[R16HD_HEIGHT] controlTick=%llu sensorFrame=%d attempt=%d target=%d no-intersection currentLift=%.2f targetLift=%.2f stroke=0..%.2f forkTopLocal=%.2f allowed=%.2f..%.2f leftZ=%.2f h=%.2f rightZ=%.2f h=%.2f forkThickness=%.2f clearance=%.2f"), static_cast<uint64>(GFrameCounter), SensorFrameId, AutoPickupAttemptId, LockedTargetId, LiftCm, LastHeightTargetLiftCm, RequiredLiftStrokeCm, LastForkTopLocalCm, LastAllowedForkTopMinCm, LastAllowedForkTopMaxCm, ControlDetection.LeftOpeningCenterInForkCm.Z, LeftHeight, ControlDetection.RightOpeningCenterInForkCm.Z, RightHeight, Dimensions.ForkThicknessCm, AutoForkOpeningBottomClearanceCm);
			AutoPickupStatus=FString::Printf(TEXT("height target %.1fcm outside stroke 0..%.1f; RGB-D remeasure %d/3"), LastHeightTargetLiftCm, RequiredLiftStrokeCm, InvalidHeightRangeVisionFrames);
			if (InvalidHeightRangeVisionFrames >= 3) CancelAutoPickup(TEXT("measured opening height is outside physical lift stroke on three distinct RGB-D frames"), true);
			return;
		}
		// Height can be corrected with the chassis stopped even when lateral or
		// heading alignment will later require a vehicle manoeuvre. Previously
		// those branches returned before the lift command, leaving the tines below
		// a correctly measured shelf opening indefinitely.
		LiftCorrection = LastHeightTargetLiftCm - LiftCm;
		if (FMath::Abs(LiftCorrection) > AutoVerticalToleranceCm)
		{
			AutoLiftInput = FMath::Sign(LiftCorrection) * .15f;
			AlignmentStableFrames = 0; LastStableAlignmentVisionFrame = -1;
			AutoPickupStatus = FString::Printf(TEXT("RGB-D 높이 정렬: 현재 %.1f / 목표 %.1fcm"), LiftCm, LastHeightTargetLiftCm);
			if (bNewHeightSensorDecision) UE_LOG(LogTemp, Log, TEXT("[R16HD_HEIGHT_COMMAND] attempt=%d target=%d analysis=%d lift=%.2f targetLift=%.2f correction=%.2f input=%.2f"), AutoPickupAttemptId, LockedTargetId, LastVisionFrameNumber, LiftCm, LastHeightTargetLiftCm, LiftCorrection, AutoLiftInput);
			return;
		}
		if (DirectionErrorDeg > AutoDirectionToleranceDeg) { SetAutoPickupState(EAutoPickupState::Approaching, TEXT("높이 확인 후 차체 방향 재정렬")); return; }
		// Use each measured aperture and the actual tine centres, rather than
		// requiring the midpoint to be within an arbitrary 1.2 cm.
		const FTransform ClearanceFrame = ForkCarriage->GetComponentTransform();
		const float TineY0 = ClearanceFrame.InverseTransformPosition(LeftForkCollision->GetComponentLocation()).Y;
		const float TineY1 = ClearanceFrame.InverseTransformPosition(RightForkCollision->GetComponentLocation()).Y;
		const bool bLeftFirst = ControlDetection.LeftOpeningCenterInForkCm.Y <= ControlDetection.RightOpeningCenterInForkCm.Y;
		const float OpeningY0 = bLeftFirst ? ControlDetection.LeftOpeningCenterInForkCm.Y : ControlDetection.RightOpeningCenterInForkCm.Y;
		const float OpeningY1 = bLeftFirst ? ControlDetection.RightOpeningCenterInForkCm.Y : ControlDetection.LeftOpeningCenterInForkCm.Y;
		const float OpeningW0 = bLeftFirst ? ControlDetection.LeftMeasuredOpeningWidthCm : ControlDetection.RightMeasuredOpeningWidthCm;
		const float OpeningW1 = bLeftFirst ? ControlDetection.RightMeasuredOpeningWidthCm : ControlDetection.LeftMeasuredOpeningWidthCm;
		const float Margin0 = OpeningW0 * .5f - Dimensions.ForkWidthCm * .5f - AutoForkOpeningSideClearanceCm - FMath::Abs(FMath::Min(TineY0, TineY1) - OpeningY0);
		const float Margin1 = OpeningW1 * .5f - Dimensions.ForkWidthCm * .5f - AutoForkOpeningSideClearanceCm - FMath::Abs(FMath::Max(TineY0, TineY1) - OpeningY1);
		const bool bBothTinesFit = OpeningW0 > 0.f && OpeningW1 > 0.f && Margin0 >= 0.f && Margin1 >= 0.f;
		if (!bBothTinesFit && FMath::Abs(LateralError) > Dimensions.ForkSideShiftCm) { SetAutoPickupState(EAutoPickupState::Approaching, TEXT("포크 좌우 행정을 초과 — 차체 접근·방향 정렬로 복귀")); return; }
		// The physical-stroke decision above is authoritative.  The merged
		// controller used to repeat a camera-local correction here as if it were
		// an absolute lift stroke, which rejected a reachable target before E/Q
		// could move.  Drive E/Q from the already-validated absolute target.
		LiftCorrection = LastHeightTargetLiftCm - LiftCm;
		AutoSideShiftInput = bBothTinesFit ? 0.f : FMath::Sign(LateralError) * .7f;
		AutoLiftInput = FMath::IsNearlyZero(LiftCorrection, AutoVerticalToleranceCm) ? 0.f : FMath::Sign(LiftCorrection) * .15f;
		if (bBothTinesFit && FMath::Abs(LiftCorrection) <= AutoVerticalToleranceCm) { if (LastStableAlignmentVisionFrame != LastVisionFrameNumber) { ++AlignmentStableFrames; LastStableAlignmentVisionFrame = LastVisionFrameNumber; } } else { AlignmentStableFrames = 0; LastStableAlignmentVisionFrame = -1; }
		AutoPickupStatus = FString::Printf(TEXT("삽입 대기: 안정 %d/3, 좌우 %.1fcm, 포크 여유 %.1f/%.1fcm, 높이 %.1fcm, 방향 %.1fdeg"), AlignmentStableFrames, LateralError, Margin0, Margin1, LiftCorrection, DirectionErrorDeg);
		if (bNewHeightSensorDecision) UE_LOG(LogTemp, Log, TEXT("[R16HD_INSERT_GATE] attempt=%d target=%d sensor=%d analysis=%d stable=%d/3 lateral=%.2f lift=%.2f yaw=%.2f reason=%s"), AutoPickupAttemptId, LockedTargetId, SensorFrameId, LastVisionFrameNumber, AlignmentStableFrames, LateralError, LiftCorrection, DirectionErrorDeg, AlignmentStableFrames < 3 ? TEXT("alignment not stable") : TEXT("checking both forks and path"));
		if (AlignmentStableFrames >= 3)
		{
			// After the pre-approach alignment has completed, retain the present R/F
			// position and insert by moving the complete chassis slowly forward.
			// This keeps both physical tine collision shapes and pallet contact in
			// the same sweep path; no attachment or collision bypass is used.
			if (bFresh)
			{
				// The midpoint alone cannot prove that both tines fit through their
				// respective openings.  Check each measured opening in the current
				// carriage frame, including its lateral clearance.
				const FTransform ForkFrame = ForkCarriage->GetComponentTransform();
				const float ForkA = ForkFrame.InverseTransformPosition(LeftForkCollision->GetComponentLocation()).Y;
				const float ForkB = ForkFrame.InverseTransformPosition(RightForkCollision->GetComponentLocation()).Y;
				const bool bOpeningAIsLower = ControlDetection.LeftOpeningCenterInForkCm.Y <= ControlDetection.RightOpeningCenterInForkCm.Y;
				const float OpeningA = bOpeningAIsLower ? ControlDetection.LeftOpeningCenterInForkCm.Y : ControlDetection.RightOpeningCenterInForkCm.Y;
				const float OpeningB = bOpeningAIsLower ? ControlDetection.RightOpeningCenterInForkCm.Y : ControlDetection.LeftOpeningCenterInForkCm.Y;
				const float WidthA = bOpeningAIsLower ? ControlDetection.LeftMeasuredOpeningWidthCm : ControlDetection.RightMeasuredOpeningWidthCm;
				const float WidthB = bOpeningAIsLower ? ControlDetection.RightMeasuredOpeningWidthCm : ControlDetection.LeftMeasuredOpeningWidthCm;
				const float NeededA = Dimensions.ForkWidthCm * .5f + AutoForkOpeningSideClearanceCm + FMath::Abs(FMath::Min(ForkA, ForkB) - OpeningA);
				const float NeededB = Dimensions.ForkWidthCm * .5f + AutoForkOpeningSideClearanceCm + FMath::Abs(FMath::Max(ForkA, ForkB) - OpeningB);
				if (!bFresh || WidthA <= 0.f || WidthB <= 0.f || WidthA * .5f < NeededA || WidthB * .5f < NeededB)
				{
					AutoPickupStatus = FString::Printf(TEXT("hold: both fork clearances need fresh RGB-D (opening %.1f/%.1f cm, required %.1f/%.1f cm)"), WidthA, WidthB, 2.f * NeededA, 2.f * NeededB);
					if (bNewHeightSensorDecision) UE_LOG(LogTemp, Warning, TEXT("[R16HD_INSERT_GATE] attempt=%d target=%d sensor=%d analysis=%d reason=fork-clearance opening=%.2f/%.2f required=%.2f/%.2f"), AutoPickupAttemptId, LockedTargetId, SensorFrameId, LastVisionFrameNumber, WidthA, WidthB, 2.f*NeededA, 2.f*NeededB);
					return;
				}
				float ChassisTipToFront, ChassisRemainingAdvance, ChassisReachRemaining, ChassisAdvancePlan, ChassisVerifiedLateral, ChassisVerifiedLift;
				if (!ComputeAutoInsertionGeometry(ControlDetection, ChassisTipToFront, ChassisRemainingAdvance, ChassisReachRemaining, ChassisAdvancePlan, ChassisVerifiedLateral, ChassisVerifiedLift))
				{
					CancelAutoPickup(TEXT("final chassis insertion geometry is not measured"), true);
					return;
				}
				const float VerifiedInsertionDepthCm = FMath::Max(AutoRequiredInsertionCm, Dimensions.ForkLengthCm - 10.f);
				AutoRequiredForkAdvanceCm = FMath::Max(0.f, ChassisTipToFront + VerifiedInsertionDepthCm);
				if (!AutoPickupSelectedPallet.IsValid())
				{
					AutoPickupStatus = TEXT("hold: select the target pallet before verifying the insertion path");
					return;
				}
				const FVector PlannedDelta = GetActorForwardVector().GetSafeNormal2D() * AutoRequiredForkAdvanceCm;
				FHitResult PlannedHit;
				if (SweepForkliftBody(PlannedDelta, TEXT("auto insertion planned body path"), PlannedHit) ||
					IsForkAxisMotionBlockedByFixedObstacle(PlannedDelta, TEXT("auto insertion planned fork path")))
				{
					AutoPickupStatus = FString::Printf(TEXT("hold: planned straight insertion path blocked by %s"), *GetNameSafe(PlannedHit.GetActor()));
					if (bNewHeightSensorDecision) UE_LOG(LogTemp, Warning, TEXT("[R16HD_INSERT_GATE] attempt=%d target=%d sensor=%d analysis=%d reason=path-blocked actor=%s travel=%.2f"), AutoPickupAttemptId, LockedTargetId, SensorFrameId, LastVisionFrameNumber, *GetNameSafe(PlannedHit.GetActor()), AutoRequiredForkAdvanceCm);
					return;
				}
				AutoRequiredForwardTravelCm = AutoRequiredForkAdvanceCm;
				AutoMaximumForwardTravelCm = AutoRequiredForwardTravelCm + 1.f;
				AutoInsertionStartLocation = GetActorLocation();
				AutoInsertionStartForward = GetActorForwardVector().GetSafeNormal2D();
				AutoInsertionTargetStartLocation = AutoPickupSelectedPallet->GetActorLocation();
				AutoInsertionTargetStartRotation = AutoPickupSelectedPallet->GetActorQuat();
				bAutoInsertionPlanEntryConfirmed = false;
				AutoInsertionPlanTimeoutSeconds = FMath::Max(10.f, AutoRequiredForwardTravelCm / 1.f + 10.f);
				AutoInsertionInitialGapCm = ChassisTipToFront;
				AutoInsertionLastObservedTravelCm = 0.f;
				AutoInsertionLastObservedTime = ControlDetection.TimestampSeconds;
				AutoInsertionLastProgressTime = GetWorld()->GetTimeSeconds();
				AutoInsertionProgressCm = 0.f;
				AutoInsertionConflictStartTime = -BIG_NUMBER;
				AutoInsertionHeightUnavailableStartTime = -BIG_NUMBER;
				AutoInsertionHeightUnavailableAnalysisFrame = -1;
				AutoInsertionConflictAnalysisFrame = -1;
				AutoInsertionConflictFrames = 0;
				LockedOpeningDetection = ControlDetection;
				const FTransform VerifiedForkFrame = ForkCarriage->GetComponentTransform();
				AutoInsertionOpeningWorld[0] = VerifiedForkFrame.TransformPosition(ControlDetection.LeftOpeningCenterInForkCm);
				AutoInsertionOpeningWorld[1] = VerifiedForkFrame.TransformPosition(ControlDetection.RightOpeningCenterInForkCm);
				AutoInsertionOpeningUp = VerifiedForkFrame.GetUnitAxis(EAxis::Z);
				AutoInsertionOpeningHeight[0] = ControlDetection.LeftMeasuredOpeningHeightCm;
				AutoInsertionOpeningHeight[1] = ControlDetection.RightMeasuredOpeningHeightCm;
				AutoInsertionOpeningWidth[0] = ControlDetection.LeftMeasuredOpeningWidthCm;
				AutoInsertionOpeningWidth[1] = ControlDetection.RightMeasuredOpeningWidthCm;
				AutoInsertionStartLiftCm = LiftCm;
				AutoInsertionStartSideShiftCm = SideShiftCm;
				AutoInsertionBaselineLateralCm = ChassisVerifiedLateral;
				bAutoInsertionOcclusionConfirmed = false;
				AutoInsertionStartReachCm = ReachCm;
				AutoReachTargetCm = ReachCm;
				AutoSideShiftInput = AutoLiftInput = AutoReachInput = 0.f;
				UE_LOG(LogTemp, Warning, TEXT("[R16HD_RECOVERY] insertion attempt=%d target=%d sensor=%d analysis=%d time=%.3f tipToFront=%.2f travel=%.2f"), AutoPickupAttemptId, LockedTargetId, SensorFrameId, LastVisionFrameNumber, GetWorld()->GetTimeSeconds(), ChassisTipToFront, AutoRequiredForwardTravelCm);
				SetAutoPickupState(EAutoPickupState::Inserting, FString::Printf(TEXT("RGB-D aligned; validated straight path %.1fcm, up to 12cm/s, R/F held"), AutoRequiredForwardTravelCm));
				return;
			}
			AutoPickupStatus = TEXT("hold: fresh RGB-D required to validate the straight insertion path");
			return;
		}
		// Alignment may intentionally wait through short RGB-D dropouts.  The
		// recovery timer above owns loss handling; this is only a final actuator
		// safety ceiling, not a six-second observation deadline.
		if (AutoPickupStateElapsed > 20.f) CancelAutoPickup(TEXT("인양·좌우 정렬이 장시간 안정화되지 않음"), true); return;
	}
	if (AutoPickupState == EAutoPickupState::Inserting)
	{
	{
		// Chassis insertion: R/F remains fixed.  The vehicle sweep is therefore
		// the real contact path of the forks and dynamic pallet.
		AutoReachInput = 0.f;
		AutoSteerInput = 0.f;
		const float ChassisTravel = FMath::Max(0.f, FVector::DotProduct(GetActorLocation() - AutoInsertionStartLocation, AutoInsertionStartForward));
		LastAutoInsertionTravelCm = ChassisTravel;
		const bool bInsertionControlGeometry = bHasControlGeometry;
		const float InsertionNow = GetWorld()->GetTimeSeconds();
        // The safety interlock is evaluated later in the tick. Preserve the
        // validated plan while a moving vehicle yields, and keep requesting
        // drive so the interlock tests the path again and releases normally.
        const bool bTrafficYield = SafetyInterlockStatus.StartsWith(TEXT("통행 양보 정지:")) ||
            SafetyInterlockStatus.StartsWith(TEXT("재출발 대기:"));
        if (bTrafficYield && !bImpactSafetyStopActive)
        {
            AutoInsertionLastProgressTime = InsertionNow;
            AutoPickupStateElapsed = FMath::Max(0.f, AutoPickupStateElapsed - DeltaSeconds);
        }
		if (ChassisTravel >= AutoInsertionProgressCm + .5f) { AutoInsertionProgressCm = ChassisTravel; AutoInsertionLastProgressTime = InsertionNow; }
		if (bFresh && !bAutoInsertionOcclusionConfirmed) { AutoInsertionLastObservedTravelCm = ChassisTravel; AutoInsertionLastObservedTime = ControlDetection.TimestampSeconds; }
		const float HeadingCos = FVector::DotProduct(AutoInsertionStartForward, GetActorForwardVector().GetSafeNormal2D());
		const bool bHeadingSafe = HeadingCos >= FMath::Cos(FMath::DegreesToRadians(2.f));
		const FVector InsertionRight(-AutoInsertionStartForward.Y, AutoInsertionStartForward.X, 0.f);
		const float CrossTrackError = FVector::DotProduct(GetActorLocation() - AutoInsertionStartLocation, InsertionRight);
		const bool bCrossTrackSafe = FMath::Abs(CrossTrackError) <= 2.f;
		const bool bForkAxesHeld = FMath::Abs(LiftCm - AutoInsertionStartLiftCm) <= .1f && FMath::Abs(SideShiftCm - AutoInsertionStartSideShiftCm) <= .1f && FMath::Abs(ReachCm - AutoInsertionStartReachCm) <= .1f;
		// Fork contact can nudge a dynamic pallet along the insertion axis.
		// Keep the lateral and vertical limits tight so a pallet displaced by
		// another vehicle or a misaligned fork still stops the operation.
		const FVector TargetMovement = AutoPickupSelectedPallet.IsValid()
			? AutoPickupSelectedPallet->GetActorLocation() - AutoInsertionTargetStartLocation : FVector::ZeroVector;
		const float TargetLongitudinalMovement = FVector::DotProduct(TargetMovement, AutoInsertionStartForward);
		const float TargetLateralMovement = FVector::DotProduct(TargetMovement, InsertionRight);
		const bool bTargetStationary = AutoPickupSelectedPallet.IsValid() &&
			TargetLongitudinalMovement >= -5.f && TargetLongitudinalMovement <= 15.f &&
			FMath::Abs(TargetLateralMovement) <= 5.f && FMath::Abs(TargetMovement.Z) <= 5.f &&
			AutoInsertionTargetStartRotation.AngularDistance(AutoPickupSelectedPallet->GetActorQuat()) <= FMath::DegreesToRadians(3.f);
		const bool bRecentBlock = bImpactSafetyStopActive || (LastCollisionHit.bBlockingHit && InsertionNow <= LastCollisionHitExpireTime);
		// Verify that a visible fork mesh actually intersects an observation ray.
		// Its world-space bounds are conservative, so this is an occlusion
		// candidate rather than proof of a clear path; distance/time/collision
		// gates below bound any unobserved movement.
		const auto ForkOccludes = [this](const FVector& TargetWorld)
		{
			if (!PalletSensorCapture || bSensorOcclusionDiagnosticHideForks) return false;
			const FVector Start = PalletSensorCapture->GetComponentLocation();
			const FVector Direction = TargetWorld - Start;
			if (Direction.IsNearlyZero()) return false;
			for (const UPrimitiveComponent* Part : {static_cast<const UPrimitiveComponent*>(LeftForkVisual.Get()), static_cast<const UPrimitiveComponent*>(RightForkVisual.Get())})
			{
				if (Part && Part->IsVisible() && FMath::LineBoxIntersection(Part->Bounds.GetBox(), Start, TargetWorld, Direction)) return true;
			}
			return false;
		};
		const bool bForkBlocksObservation = bLockedTargetWorldValid && (ForkOccludes(LockedTargetLeftWorld) || ForkOccludes(LockedTargetRightWorld));
		const float BlindTravel = ChassisTravel - AutoInsertionLastObservedTravelCm;
		const float BlindAge = InsertionNow - AutoInsertionLastObservedTime;
		// Once both forks, target identity and the complete straight path have
		// been verified, carry that bounded plan through the entry approach as
		// well as actual fork occlusion.  A stale image cannot change the plan.
		const bool bExpectedForkOcclusion = !bFresh && bHeadingSafe && bCrossTrackSafe && bTargetStationary && !bRecentBlock &&
			AutoPickupStateElapsed <= AutoInsertionPlanTimeoutSeconds && InsertionNow - AutoInsertionLastProgressTime <= 3.f &&
			ChassisTravel <= AutoMaximumForwardTravelCm;
		const float ProgressAge = InsertionNow - AutoInsertionLastProgressTime;
		if (!bHeadingSafe || !bCrossTrackSafe || !bForkAxesHeld || !bTargetStationary || bRecentBlock ||
			AutoPickupStateElapsed > AutoInsertionPlanTimeoutSeconds || ProgressAge > 3.f || ChassisTravel > AutoMaximumForwardTravelCm)
		{
			UE_LOG(LogTemp, Warning, TEXT("[R16HD_INSERT_STOP] vehicle=%d attempt=%d target=%d sensor=%d analysis=%d travel=%.2f goal=%.2f remaining=%.2f elapsed=%.2f timeout=%.2f progressAge=%.2f headingDeg=%.2f lateral=%.2f targetMove=%.2f axis=(%.2f,%.2f,%.2f) collision=%d fresh=%d forkOcclusion=%d blind=%.2f/%.2f"),
				FleetId + 1, AutoPickupAttemptId, LockedTargetId, LastProcessedSensorFrameId, LastVisionFrameNumber, ChassisTravel, AutoRequiredForwardTravelCm,
				FMath::Max(0.f, AutoRequiredForwardTravelCm - ChassisTravel), AutoPickupStateElapsed, AutoInsertionPlanTimeoutSeconds, ProgressAge,
				FMath::RadiansToDegrees(FMath::Acos(FMath::Clamp(HeadingCos, -1.f, 1.f))), CrossTrackError,
				AutoPickupSelectedPallet.IsValid() ? TargetMovement.Size() : -1.f,
				TargetLongitudinalMovement, TargetLateralMovement, TargetMovement.Z,
				bRecentBlock, bFresh, bForkBlocksObservation, BlindTravel, BlindAge);
			const TCHAR* Reason = !bHeadingSafe ? TEXT("삽입 중 방향 이탈") : !bCrossTrackSafe ? TEXT("삽입 중 좌우 경로 이탈") : !bForkAxesHeld ? TEXT("삽입 중 포크 축 위치 변경") :
				!bTargetStationary ? TEXT("삽입 중 대상 이동 또는 대상 없음") : bRecentBlock ? TEXT("삽입 중 충돌 감지") :
				ProgressAge > 3.f ? TEXT("삽입 중 실제 전진 정체") : AutoPickupStateElapsed > AutoInsertionPlanTimeoutSeconds ? TEXT("삽입 계획 시간 초과") : TEXT("삽입 계획 거리 초과");
			CancelAutoPickup(Reason, true);
			return;
		}
		// Once both real tips have crossed the previously measured front plane,
		// verify their current physical clearance against the original openings.
		// The openings visible around inserted forks can be truncated or contain
		// fork pixels, so those later boxes cannot replace the verified path.
		if (!bAutoInsertionPlanEntryConfirmed && bHeadingSafe && bCrossTrackSafe && bForkAxesHeld &&
			bTargetStationary && !bRecentBlock && ChassisTravel >= FMath::Max(0.f, AutoInsertionInitialGapCm) &&
			LeftForkCollision && RightForkCollision)
		{
			const auto FitsOpening = [&](const UBoxComponent* Fork, int32 Index)
			{
				const FVector Tip = Fork->GetComponentTransform().TransformPosition(FVector(Fork->GetScaledBoxExtent().X, 0.f, 0.f));
				const FVector Delta = Tip - (AutoInsertionOpeningWorld[Index] + TargetMovement);
				const float Depth = FVector::DotProduct(Delta, AutoInsertionStartForward);
				const float Lateral = FMath::Abs(FVector::DotProduct(Delta, InsertionRight));
				const float Vertical = FMath::Abs(FVector::DotProduct(Delta, AutoInsertionOpeningUp));
				return Depth >= 1.f && AutoInsertionOpeningWidth[Index] > 0.f && AutoInsertionOpeningHeight[Index] > 0.f &&
					Lateral + Fork->GetScaledBoxExtent().Y + AutoForkOpeningSideClearanceCm <= AutoInsertionOpeningWidth[Index] * .5f &&
					Vertical + Fork->GetScaledBoxExtent().Z + AutoForkOpeningBottomClearanceCm <= AutoInsertionOpeningHeight[Index] * .5f;
			};
			bAutoInsertionPlanEntryConfirmed =
				(FitsOpening(LeftForkCollision, 0) && FitsOpening(RightForkCollision, 1)) ||
				(FitsOpening(LeftForkCollision, 1) && FitsOpening(RightForkCollision, 0));
			if (bAutoInsertionPlanEntryConfirmed)
			{
				AutoInsertionConflictStartTime = AutoInsertionHeightUnavailableStartTime = -BIG_NUMBER;
				AutoInsertionConflictFrames = 0;
				UE_LOG(LogTemp, Warning, TEXT("[R16HD_INSERT_ENTRY] vehicle=%d target=%d sensor=%d analysis=%d travel=%.2f gap=%.2f remaining=%.2f: both tips inside verified openings"),
					FleetId + 1, LockedTargetId, LastProcessedSensorFrameId, LastVisionFrameNumber, ChassisTravel,
					AutoInsertionInitialGapCm, FMath::Max(0.f, AutoRequiredForwardTravelCm - ChassisTravel));
			}
		}
		if (!bInsertionControlGeometry && !bExpectedForkOcclusion && !bAutoInsertionPlanEntryConfirmed)
		{
			UE_LOG(LogTemp, Warning, TEXT("[R16HD_INSERT_STOP] attempt=%d target=%d sensor=%d analysis=%d reason=observation-unavailable travel=%.2f goal=%.2f forkOcclusion=%d"), AutoPickupAttemptId, LockedTargetId, LastProcessedSensorFrameId, LastVisionFrameNumber, ChassisTravel, AutoRequiredForwardTravelCm, bForkBlocksObservation);
			bResumeAlignmentAfterTracking = true;
			SetAutoPickupState(EAutoPickupState::Approaching, TEXT("insertion observation unavailable or bounded occlusion limit reached; hold and reacquire"));
			return;
		}
		if (AutoInsertionHeightUnavailableStartTime > -BIG_NUMBER * .5f && !bFresh)
		{
			AutoInsertionLastProgressTime = InsertionNow;
			AutoPickupStatus = TEXT("삽입 정지: 높이 유효성 재확인 대기");
			if (InsertionNow - AutoInsertionHeightUnavailableStartTime > 2.f) CancelAutoPickup(TEXT("삽입 높이 유효성 확인 실패"), true);
			return;
		}
		if (AutoInsertionConflictStartTime > -BIG_NUMBER * .5f && !bFresh)
		{
			AutoInsertionLastProgressTime = InsertionNow;
			AutoPickupStatus = TEXT("삽입 일시 정지: 상충된 RGB-D 관측 재확인 대기");
			if (InsertionNow - AutoInsertionConflictStartTime > 2.f) CancelAutoPickup(TEXT("삽입 관측 불일치 재확인 실패"), true);
			return;
		}
		if (bInsertionControlGeometry && !bAutoInsertionOcclusionConfirmed && !bAutoInsertionPlanEntryConfirmed)
		{
			float TipToFront, RemainingAdvance, ReachRemaining, ChassisAdvance, LateralError, LiftCorrection;
			bool bHeightTargetValid = false;
			const bool bGeometryValid = ComputeAutoInsertionGeometry(ControlDetection, TipToFront, RemainingAdvance, ReachRemaining, ChassisAdvance, LateralError, LiftCorrection, &bHeightTargetValid);
			const FTransform InsertionForkFrame = ForkCarriage ? ForkCarriage->GetComponentTransform() : FTransform::Identity;
			const float ForkY0 = LeftForkCollision ? InsertionForkFrame.InverseTransformPosition(LeftForkCollision->GetComponentLocation()).Y : 0.f;
			const float ForkY1 = RightForkCollision ? InsertionForkFrame.InverseTransformPosition(RightForkCollision->GetComponentLocation()).Y : 0.f;
			const bool bOpeningLeftFirst = ControlDetection.LeftOpeningCenterInForkCm.Y <= ControlDetection.RightOpeningCenterInForkCm.Y;
			const float ObsY0 = bOpeningLeftFirst ? ControlDetection.LeftOpeningCenterInForkCm.Y : ControlDetection.RightOpeningCenterInForkCm.Y;
			const float ObsY1 = bOpeningLeftFirst ? ControlDetection.RightOpeningCenterInForkCm.Y : ControlDetection.LeftOpeningCenterInForkCm.Y;
			const float ObsW0 = bOpeningLeftFirst ? ControlDetection.LeftMeasuredOpeningWidthCm : ControlDetection.RightMeasuredOpeningWidthCm;
			const float ObsW1 = bOpeningLeftFirst ? ControlDetection.RightMeasuredOpeningWidthCm : ControlDetection.LeftMeasuredOpeningWidthCm;
			const float ForkMargin0 = ObsW0*.5f - Dimensions.ForkWidthCm*.5f - AutoForkOpeningSideClearanceCm - FMath::Abs(FMath::Min(ForkY0,ForkY1)-ObsY0);
			const float ForkMargin1 = ObsW1*.5f - Dimensions.ForkWidthCm*.5f - AutoForkOpeningSideClearanceCm - FMath::Abs(FMath::Max(ForkY0,ForkY1)-ObsY1);
			const bool bCurrentTinesFit = ObsW0 > 0.f && ObsW1 > 0.f && ForkMargin0 >= 0.f && ForkMargin1 >= 0.f;
			bool bVerifiedOccludedHeight = false;
			if (bGeometryValid && !bHeightTargetValid && PalletSensorCapture && ForkCarriage &&
				ChassisTravel >= FMath::Max(0.f, AutoInsertionInitialGapCm) &&
				FMath::Abs(LiftCm - AutoInsertionStartLiftCm) <= .1f &&
				FMath::Abs(SideShiftCm - AutoInsertionStartSideShiftCm) <= .1f &&
				FMath::Abs(ReachCm - AutoInsertionStartReachCm) <= .1f &&
				FMath::Abs(LateralError - AutoInsertionBaselineLateralCm) <= AutoForkOpeningSideClearanceCm + 1.f)
			{
				// Compare observed vertical bounds with the immutable pre-entry RGB-D
				// boundaries.  A shorter box is partial only if actual fork collision
				// geometry intersects a capture ray to the missing opening area.
				const FTransform CurrentForkFrame = ForkCarriage->GetComponentTransform();
				const FVector Centers[2] = {CurrentForkFrame.TransformPosition(ControlDetection.LeftOpeningCenterInForkCm), CurrentForkFrame.TransformPosition(ControlDetection.RightOpeningCenterInForkCm)};
				const float Heights[2] = {ControlDetection.LeftMeasuredOpeningHeightCm, ControlDetection.RightMeasuredOpeningHeightCm};
				const FVector OpeningRight = FVector::CrossProduct(AutoInsertionOpeningUp, AutoInsertionStartForward).GetSafeNormal();
				bool bBoundsConsistent = true, bSawTruncation = false, bAllTruncationsOccluded = true;
				for (int32 Index = 0; Index < 2; ++Index)
				{
					const float OriginalHeight = AutoInsertionOpeningHeight[Index];
					const float ObservedHeight = Heights[Index];
					const float CentreDelta = FVector::DotProduct(Centers[Index] - AutoInsertionOpeningWorld[Index], AutoInsertionOpeningUp);
					if (OriginalHeight <= 1.f || ObservedHeight <= 1.f || AutoInsertionOpeningWidth[Index] <= 1.f ||
						FMath::Abs(FVector::DotProduct(Centers[Index] - AutoInsertionOpeningWorld[Index], OpeningRight)) > AutoInsertionOpeningWidth[Index] * .5f)
					{ bBoundsConsistent = false; break; }
					const float Bottom = CentreDelta - ObservedHeight * .5f, Top = CentreDelta + ObservedHeight * .5f;
					if (Bottom < -OriginalHeight * .5f - 1.f || Top > OriginalHeight * .5f + 1.f) { bBoundsConsistent = false; break; }
					const bool bTruncated = ObservedHeight + 1.f < OriginalHeight;
					if (!bTruncated) continue;
					bSawTruncation = true;
					bool bMissingAreaOccluded = false;
					FCollisionQueryParams Params(SCENE_QUERY_STAT(AutoInsertionOpeningOcclusion), false);
					for (int32 Row = 0; Row < 5 && !bMissingAreaOccluded; ++Row)
					{
						const float Z = OriginalHeight * (static_cast<float>(Row) / 4.f - .5f);
						if (Z >= Bottom && Z <= Top) continue;
						for (int32 Col = -1; Col <= 1 && !bMissingAreaOccluded; ++Col)
						{
							const FVector End = AutoInsertionOpeningWorld[Index] + AutoInsertionOpeningUp * Z + OpeningRight * (AutoInsertionOpeningWidth[Index] * .3f * Col);
							FHitResult Hit;
							for (UBoxComponent* Fork : {LeftForkCollision.Get(), RightForkCollision.Get()})
								if (Fork && Fork->LineTraceComponent(Hit, DepthFrameCameraTransform.GetLocation(), End, Params)) { bMissingAreaOccluded = true; break; }
						}
					}
					bAllTruncationsOccluded &= bMissingAreaOccluded;
				}
				bVerifiedOccludedHeight = bBoundsConsistent && bSawTruncation && bAllTruncationsOccluded;
				if (bVerifiedOccludedHeight) bAutoInsertionOcclusionConfirmed = true;
				if (bVerifiedOccludedHeight && AutoInsertionHeightUnavailableAnalysisFrame != LastVisionFrameNumber)
				{
					AutoInsertionHeightUnavailableAnalysisFrame = LastVisionFrameNumber;
					UE_LOG(LogTemp, Log, TEXT("[R16HD_INSERT_OCCLUSION] target=%d analysis=%d originalHeight=%.2f/%.2f observedHeight=%.2f/%.2f travel=%.2f remaining=%.2f"), LockedTargetId, LastVisionFrameNumber, AutoInsertionOpeningHeight[0], AutoInsertionOpeningHeight[1], Heights[0], Heights[1], ChassisTravel, FMath::Max(0.f, AutoRequiredForwardTravelCm-ChassisTravel));
				}
			}
			if (!bGeometryValid || (!bHeightTargetValid && !bVerifiedOccludedHeight))
			{
				if (AutoInsertionHeightUnavailableStartTime <= -BIG_NUMBER * .5f) AutoInsertionHeightUnavailableStartTime = InsertionNow;
				AutoInsertionLastProgressTime = InsertionNow;
				if (AutoInsertionHeightUnavailableAnalysisFrame != LastVisionFrameNumber)
				{
					AutoInsertionHeightUnavailableAnalysisFrame = LastVisionFrameNumber;
					float MinTop, MaxTop, CurrentTop, TargetStroke;
					const bool bHeightMeasured = ComputeOpeningHeightAlignment(ControlDetection, MinTop, MaxTop, CurrentTop, TargetStroke);
					const TCHAR* HeightReason = !bHeightMeasured ? TEXT("height-unmeasured") : MinTop > MaxTop ? TEXT("opening-interval-empty") : TEXT("lift-stroke-no-intersection");
					UE_LOG(LogTemp, Warning, TEXT("[R16HD_INSERT_HEIGHT] attempt=%d target=%d capture=%d analysis=%d reason=%s allowed=%.2f..%.2f forkTop=%.2f lift=%.2f stroke=0..%.2f travel=%.2f remaining=%.2f"), AutoPickupAttemptId, LockedTargetId, LastProcessedSensorFrameId, LastVisionFrameNumber, HeightReason, MinTop, MaxTop, CurrentTop, LiftCm, RequiredLiftStrokeCm, ChassisTravel, FMath::Max(0.f, AutoRequiredForwardTravelCm - ChassisTravel));
				}
				AutoPickupStatus = TEXT("삽입 정지: 새 높이 측정 또는 도달 가능 구간 확인 대기");
				if (InsertionNow - AutoInsertionHeightUnavailableStartTime > 2.f) CancelAutoPickup(TEXT("삽입 높이 유효성 확인 실패"), true);
				return;
			}
			AutoInsertionHeightUnavailableStartTime = -BIG_NUMBER;
			if (!bVerifiedOccludedHeight) AutoInsertionHeightUnavailableAnalysisFrame = -1;
			if (!bGeometryValid || (!bVerifiedOccludedHeight && !bCurrentTinesFit) || (!bVerifiedOccludedHeight && FMath::Abs(LiftCorrection) > AutoVerticalToleranceCm * 2.f))
			{
				if (AutoInsertionConflictStartTime <= -BIG_NUMBER * .5f) AutoInsertionConflictStartTime = InsertionNow;
				AutoInsertionLastProgressTime = InsertionNow;
				if (AutoInsertionConflictAnalysisFrame != LastVisionFrameNumber)
				{
					AutoInsertionConflictAnalysisFrame = LastVisionFrameNumber;
					++AutoInsertionConflictFrames;
					UE_LOG(LogTemp, Warning, TEXT("[R16HD_INSERT_CONFLICT] attempt=%d target=%d capture=%d analysis=%d geometry=%d lateral=%.2f baseline=%.2f margins=%.2f/%.2f lift=%.2f limit=%.2f travel=%.2f remaining=%.2f frames=%d"), AutoPickupAttemptId, LockedTargetId, LastProcessedSensorFrameId, LastVisionFrameNumber, bGeometryValid, LateralError, AutoInsertionBaselineLateralCm, ForkMargin0, ForkMargin1, LiftCorrection, AutoVerticalToleranceCm * 2.f, ChassisTravel, FMath::Max(0.f, AutoRequiredForwardTravelCm - ChassisTravel), AutoInsertionConflictFrames);
				}
				AutoPickupStatus = TEXT("삽입 일시 정지: 새 RGB-D 측정이 경로와 불일치, 재확인 중");
				if (AutoInsertionConflictFrames >= 2 || InsertionNow - AutoInsertionConflictStartTime > 2.f)
				{
					if (ChassisTravel < FMath::Max(0.f, AutoInsertionInitialGapCm) && AutoPickupRecoveryBackoutAttempts < 2 && AutoPickupSelectedPallet.IsValid())
					{
						++AutoPickupRecoveryBackoutAttempts; bDetectionBackoutAttempted = bDetectionBackoutReacquiringLockedTarget = true;
						BeginDetectionSearchMovement(AutoPickupRecoveryBackoutAttempts);
						TrackingRecoveryRecentObservations = 0; TrackingRecoveryLastAnalysisFrame = LastVisionFrameNumber; TrackingRecoveryStableFrames = 0;
						OpeningStableFrames = 0; LastStableOpeningVisionFrame = -1;
						UE_LOG(LogTemp, Warning, TEXT("[R16HD_DETECT_BACKOUT] insertion-conflict attempt=%d target=%d retry=%d/2 travel=%.2f entryGap=%.2f"), AutoPickupAttemptId, LockedTargetId, AutoPickupRecoveryBackoutAttempts, ChassisTravel, AutoInsertionInitialGapCm);
						SetAutoPickupState(EAutoPickupState::Detecting, TEXT("삽입 전 경로 불일치 — 후방 확인 후 후진·재탐색"));
					}
					else CancelAutoPickup(TEXT("삽입 관측이 검증된 경로와 반복 불일치"), true);
				}
				return;
			}
			if (AutoInsertionConflictStartTime > -BIG_NUMBER * .5f)
			{
				if (LastVisionFrameNumber == AutoInsertionConflictAnalysisFrame) return;
				UE_LOG(LogTemp, Warning, TEXT("[R16HD_INSERT_CONFLICT] resolved attempt=%d target=%d analysis=%d travel=%.2f remaining=%.2f"), AutoPickupAttemptId, LockedTargetId, LastVisionFrameNumber, ChassisTravel, FMath::Max(0.f, AutoRequiredForwardTravelCm - ChassisTravel));
				AutoInsertionConflictStartTime = -BIG_NUMBER;
				AutoInsertionConflictAnalysisFrame = -1;
				AutoInsertionConflictFrames = 0;
				AutoInsertionLastProgressTime = InsertionNow;
			}
		}
		// The validated straight path still uses per-frame body, fork and load
		// collision sweeps. Avoid a long apparent stop during the final 2.3 m.
		const float EffectiveInsertDriveFraction = FMath::Min(6.f * FMath::Clamp(AutoInsertDriveFraction, .001f, .85f), 12.f / FMath::Max(1.f, Motion.ForwardSpeedCmPerSec));
		const float RemainingTravelCm = FMath::Max(0.f, AutoRequiredForwardTravelCm - ChassisTravel);
		const float FinalStepFraction = RemainingTravelCm / FMath::Max(.001f, Motion.ForwardSpeedCmPerSec * DeltaSeconds);
		AutoDriveInput = FMath::Min(EffectiveInsertDriveFraction, FinalStepFraction);
		// Slow insertion must not look stalled while the
		// vehicle takes up driveline slack or contacts the pallet face.
		bLastAutoDriveBlocked = AutoPickupStateElapsed > 4.f && ChassisTravel < .5f;
		AutoPickupStatus = FString::Printf(TEXT("straight insertion: %.1f / %.1fcm (%s, blind %.1fcm/%.1fs, lateral %.1fcm); R/F %.1fcm"), ChassisTravel, AutoRequiredForwardTravelCm, bAutoInsertionPlanEntryConfirmed ? TEXT("both forks entered; saved plan") : (bAutoInsertionOcclusionConfirmed ? TEXT("confirmed fork occlusion; saved plan") : (bFresh ? TEXT("fresh RGB-D") : (bForkBlocksObservation ? TEXT("fork occlusion") : TEXT("verified entry path")))), BlindTravel, BlindAge, CrossTrackError, ReachCm);
		if (ChassisTravel >= AutoRequiredForwardTravelCm)
		{
			AutoDriveInput = 0.f;
			AActor* Selected = AutoPickupSelectedPallet.Get();
			if (!Selected)
			{
				CancelAutoPickup(TEXT("insertion reached: selected pallet unavailable; physical lift not started"), true);
				return;
			}
			AutoLiftStartCm = LiftCm;
			AutoLiftPalletStartZ = Selected->GetActorLocation().Z;
			SetAutoPickupState(EAutoPickupState::Lifting, TEXT("insertion reached; verifying selected pallet support and rise"));
		}
		else if (ChassisTravel > AutoMaximumForwardTravelCm || bLastAutoDriveBlocked || AutoPickupStateElapsed > AutoInsertionPlanTimeoutSeconds)
		{
			CancelAutoPickup(TEXT("slow chassis insertion blocked or timed out"), true);
		}
		return;
	}

	#if 0 // superseded R/F insertion path; retained only as merge history
		// The chassis stays still here.  R/F alone advances the real fork
		// collision bodies; the dynamic pallet is not pre-blocked, so its lift
		// remains a physical contact result rather than an attachment shortcut.
		AutoDriveInput = 0.f;
		AutoSteerInput = 0.f;
		AutoReachInput = AutoInsertSpeedScale;
		const float Travel = FMath::Max(0.f, ReachCm - AutoInsertionStartReachCm);
		LastAutoInsertionTravelCm = Travel;
		// Before the tips have entered, losing the newly observed target is not
		// an occlusion and must stop the operation.  After a short verified entry,
		// the fork/camera may hide the openings; only the prevalidated straight
		// path and measured reach are then allowed, never a stale image position.
		const bool bFreshInsertObservation = bFresh;
		const bool bExpectedForkOcclusion = Travel >= FMath::Min(5.f, AutoRequiredForkAdvanceCm * .20f) && LockedOpeningDetection.bDepthValid;
		if (!bFreshInsertObservation && !bExpectedForkOcclusion)
		{
			CancelAutoPickup(TEXT("삽입 전/중 현재 관측 상실 — 검증된 가림 조건을 만족하지 않아 정지"), true); return;
		}
		if (bFreshInsertObservation)
		{
			float TipToFront, RemainingAdvance, ReachRemaining, ChassisAdvance, LateralError, LiftCorrection;
			if (!ComputeAutoInsertionGeometry(OpeningDetection, TipToFront, RemainingAdvance, ReachRemaining, ChassisAdvance, LateralError, LiftCorrection) || FMath::Abs(LateralError) > AutoForkOpeningSideClearanceCm + 1.f || FMath::Abs(LiftCorrection) > AutoVerticalToleranceCm * 2.f)
			{
				CancelAutoPickup(TEXT("삽입 중 현재 RGB-D 정렬 오차가 허용 범위를 벗어남"), true); return;
			}
		}
		const bool bReachAtTarget = ReachCm >= AutoReachTargetCm - .5f;
		bLastAutoDriveBlocked = AutoPickupStateElapsed > 1.f && Travel < 1.f;
		AutoPickupStatus = bLastAutoDriveBlocked
			? TEXT("삽입 중 — R/F 명령은 있으나 실제 리치 이동 없음; 접촉 위치/정렬 오차 기록")
			: FString::Printf(TEXT("삽입 중 — 차체 정지, R/F 실제 %.1f / 목표 %.1fcm"), Travel, AutoRequiredForkAdvanceCm);
		if (bReachAtTarget)
		{
			AutoLiftStartCm = LiftCm; bool bBaselineSet = false;
			for (TActorIterator<AWoodPallet> It(GetWorld()); It; ++It) { AutoLiftPalletStartZ = (*It)->GetActorLocation().Z; bBaselineSet = true; break; }
			if (!bBaselineSet) for (TActorIterator<APallet> It(GetWorld()); It; ++It) { AutoLiftPalletStartZ = (*It)->GetActorLocation().Z; break; }
			SetAutoPickupState(EAutoPickupState::Lifting, TEXT("R/F 삽입 깊이 도달 — 물리 접촉 인양 시작"));
		}
		else if (AutoPickupStateElapsed > 10.f || bLastAutoDriveBlocked)
		{
			CancelAutoPickup(FString::Printf(TEXT("R/F 삽입 걸림 — 리치 %.1f/%.1fcm, 좌우 %.1fcm, 높이 %.1fcm"), Travel, AutoRequiredForkAdvanceCm, LastAlignmentLateralErrorCm, LastAlignmentLiftCorrectionCm), true);
		}
		return;
	#endif
	}
	if (AutoPickupState == EAutoPickupState::Lifting) { AutoLiftInput = AutoLiftSpeedScale; float Rise = 0.f; bLastPhysicalPalletContact = HasPhysicalPalletLift(Rise); LastPhysicalPalletRiseCm = Rise; AutoPickupStatus = bLastPhysicalPalletContact ? TEXT("인양 중 — 파레트 물리 접촉 확인") : TEXT("인양 중 — 파레트 지지 접촉 확인 대기"); if (bLastPhysicalPalletContact && Rise >= 12.f && AutoPickupStateElapsed >= .5f) { AutoLiftInput = 0.f; SetAutoPickupState(EAutoPickupState::Complete, FString::Printf(TEXT("파레트 물리 접촉 및 상승 %.1fcm 확인"), Rise)); } else if (LiftCm >= AutoLiftStartCm + AutoTestLiftCm + 10.f || AutoPickupStateElapsed > 5.f) CancelAutoPickup(TEXT("포크는 상승했으나 파레트 상승을 확인하지 못함"), true); }

	// The RGB-D/reach implementation above is the active state machine.
}
#if 0 // duplicate pre-RGB-D state-machine tail from merge
	AutoPickupStateElapsed += DeltaSeconds;
	const bool bFresh = OpeningDetection.bValid && GetWorld()->GetTimeSeconds() - OpeningDetection.TimestampSeconds <= VisionMaximumFrameAgeSeconds;
	if (AutoPickupState == EAutoPickupState::Detecting) { if (bFresh) ++OpeningStableFrames; else OpeningStableFrames = 0; AutoPickupStatus = bFresh ? FString::Printf(TEXT("삽입구 쌍 확인 — 안정 프레임 %d/3"), OpeningStableFrames) : FString::Printf(TEXT("삽입구 후보 %d개 — 유효한 쌍 없음"), LastVisionCandidateCount); if (OpeningStableFrames >= 3) { LockedOpeningDetection = OpeningDetection; SetAutoPickupState(EAutoPickupState::Aligning, TEXT("안정적인 삽입구 쌍 잠금")); } else if (AutoPickupStateElapsed > 5.f) CancelAutoPickup(TEXT("유효한 두 삽입구를 찾지 못함 — 수동 접근 위치 조정 필요"), true); return; }
	if (AutoPickupState == EAutoPickupState::Aligning)
	{
		if (!bFresh || OpeningDetection.EstimatedDistanceCm < 70.f || OpeningDetection.EstimatedDistanceCm > 260.f) { CancelAutoPickup(TEXT("영상 거리 또는 신뢰도가 범위를 벗어남 — 수동 접근 위치 조정 필요"), true); return; }
		const float LateralError = OpeningDetection.EstimatedLateralCm - SideShiftCm;
		const float Focal = PalletSensorWidthPx / (2.f * FMath::Tan(FMath::DegreesToRadians(PalletSensorFieldOfViewDeg * .5f)));
		const float OpeningCenterY = (OpeningDetection.LeftCenter.Y + OpeningDetection.RightCenter.Y) * .5f;
		// Downscreen means lower in the camera image.  Moving the carriage down
		// (negative lift) moves the opening toward the calibrated target row.
		const float LiftCorrection = -(OpeningCenterY - PalletSensorHeightPx * AutoTargetOpeningCenterYRatio) * OpeningDetection.EstimatedDistanceCm / Focal;
		LastAlignmentLateralErrorCm = LateralError; LastAlignmentLiftCorrectionCm = LiftCorrection;
		if (FMath::Abs(OpeningDetection.EstimatedLateralCm) > Dimensions.ForkSideShiftCm || LiftCm + LiftCorrection < -AutoVerticalToleranceCm || LiftCm + LiftCorrection > RequiredLiftStrokeCm + AutoVerticalToleranceCm) { CancelAutoPickup(TEXT("정렬 범위 초과 — 수동 접근 위치 조정 필요"), true); return; }
		SideShiftInput = FMath::IsNearlyZero(LateralError, 1.2f) ? 0.f : FMath::Sign(LateralError) * .7f;
		LiftInput = FMath::IsNearlyZero(LiftCorrection, AutoVerticalToleranceCm) ? 0.f : FMath::Sign(LiftCorrection) * .15f;
		if (FMath::Abs(LateralError) <= 1.2f && FMath::Abs(LiftCorrection) <= AutoVerticalToleranceCm) ++AlignmentStableFrames; else AlignmentStableFrames = 0;
		AutoPickupStatus = FString::Printf(TEXT("정렬 중 — 좌우 %.1fcm, 높이 %.1fcm"), LateralError, LiftCorrection);
		if (AlignmentStableFrames >= 3)
		{
			SideShiftInput = LiftInput = 0.f; LockedOpeningDetection = OpeningDetection;
			const FVector LeftTip = LeftForkCollision->GetComponentTransform().TransformPosition(FVector(LeftForkCollision->GetScaledBoxExtent().X, 0.f, 0.f));
			const FVector RightTip = RightForkCollision->GetComponentTransform().TransformPosition(FVector(RightForkCollision->GetScaledBoxExtent().X, 0.f, 0.f));
			const float ForkTipAheadOfCameraCm = FVector::DotProduct((LeftTip + RightTip) * .5f - PalletSensorCapture->GetComponentLocation(), PalletSensorCapture->GetForwardVector());
			const float ApproachToPalletFrontCm = LockedOpeningDetection.EstimatedDistanceCm - ForkTipAheadOfCameraCm;
			if (ApproachToPalletFrontCm < 5.f || ApproachToPalletFrontCm > AutoMaximumApproachTravelCm)
			{
				CancelAutoPickup(FString::Printf(TEXT("영상 거리 %.0fcm와 포크 끝 오프셋 %.0fcm가 맞지 않음 — 수동 접근 위치 조정 필요"), LockedOpeningDetection.EstimatedDistanceCm, ForkTipAheadOfCameraCm), true); return;
			}
			AutoRequiredForwardTravelCm = ApproachToPalletFrontCm + AutoRequiredInsertionCm;
			AutoMaximumForwardTravelCm = ApproachToPalletFrontCm + AutoMaximumInsertionCm;
			AutoInsertionStartLocation = GetActorLocation();
			SetAutoPickupState(EAutoPickupState::Inserting, FString::Printf(TEXT("정렬 완료 — 전면까지 %.0fcm, 목표 삽입 깊이 %.0fcm"), ApproachToPalletFrontCm, AutoRequiredInsertionCm));
		}
		if (AutoPickupStateElapsed > 6.f) CancelAutoPickup(TEXT("인양·좌우 정렬이 안정화되지 않음"), true); return;
	}
	if (AutoPickupState == EAutoPickupState::Inserting) { DriveInput = AutoInsertSpeedScale; const float Travel = FVector::Dist(GetActorLocation(), AutoInsertionStartLocation); LastAutoInsertionTravelCm = Travel; bLastAutoDriveBlocked = AutoPickupStateElapsed > 1.f && FMath::Abs(CurrentForwardSpeedCmPerSec) < 2.f; AutoPickupStatus = bLastAutoDriveBlocked ? TEXT("삽입 중 — 전진 명령은 있으나 실제 이동 없음") : FString::Printf(TEXT("삽입 중 — 실제 전진 %.1f / 목표 %.1fcm"), Travel, AutoRequiredForwardTravelCm); if (Travel >= AutoRequiredForwardTravelCm) { DriveInput = 0.f; AutoLiftStartCm = LiftCm; bool bBaselineSet = false; for (TActorIterator<AWoodPallet> It(GetWorld()); It; ++It) { AutoLiftPalletStartZ = (*It)->GetActorLocation().Z; bBaselineSet = true; break; } if (!bBaselineSet) for (TActorIterator<APallet> It(GetWorld()); It; ++It) { AutoLiftPalletStartZ = (*It)->GetActorLocation().Z; break; } SetAutoPickupState(EAutoPickupState::Lifting, TEXT("영상 거리+포크 끝 오프셋 기준 삽입 깊이 도달 — 물리 접촉 인양 시작")); } else if (Travel > AutoMaximumForwardTravelCm || AutoPickupStateElapsed > 12.f || bLastAutoDriveBlocked) CancelAutoPickup(TEXT("삽입이 막혔거나 거리/시간 한계 도달"), true); return; }
	if (AutoPickupState == EAutoPickupState::Lifting) { LiftInput = AutoLiftSpeedScale; float Rise = 0.f; bLastPhysicalPalletContact = HasPhysicalPalletLift(Rise); LastPhysicalPalletRiseCm = Rise; AutoPickupStatus = bLastPhysicalPalletContact ? TEXT("인양 중 — 파레트 물리 접촉 확인") : TEXT("인양 중 — 파레트 지지 접촉 확인 대기"); if (bLastPhysicalPalletContact) { LiftInput = 0.f; SetAutoPickupState(EAutoPickupState::Complete, FString::Printf(TEXT("파레트 물리 접촉 및 상승 %.1fcm 확인"), Rise)); } else if (LiftCm >= AutoLiftStartCm + AutoTestLiftCm || AutoPickupStateElapsed > 5.f) CancelAutoPickup(TEXT("포크는 상승했으나 파레트 상승을 확인하지 못함"), true); }

}

#endif
void AAutomatedForklift::LogInitialDriveOverlaps()
{
	TArray<FOverlapResult> Overlaps; FCollisionQueryParams Params(SCENE_QUERY_STAT(ForkliftInitialDriveOverlap), false, this);
	GetWorld()->OverlapMultiByChannel(Overlaps, BodyCollision->GetComponentLocation(), BodyCollision->GetComponentQuat(), BodyCollision->GetCollisionObjectType(), BodyCollision->GetCollisionShape(), Params);
	if (bEnableDriveDebug) { for (const FOverlapResult& Overlap : Overlaps) { UE_LOG(LogTemp, Warning, TEXT("Forklift initial overlap: component=%s actor=%s"), *GetNameSafe(Overlap.GetComponent()), *GetNameSafe(Overlap.GetActor())); } UE_LOG(LogTemp, Log, TEXT("Forklift collision: root=%s bodyCenter=%s bodyExtent=%s groundOrigin=%s overlaps=%d"), *GetNameSafe(GetRootComponent()), *BodyCollision->GetComponentLocation().ToString(), *BodyCollision->GetScaledBoxExtent().ToString(), *GetActorLocation().ToString(), Overlaps.Num()); }
}
void AAutomatedForklift::EmitDriveDiagnostic(const FVector& StartLocation, const FVector& EndLocation, const FHitResult& Hit)
{
	if (!bEnableDriveDebug) return; DriveDebugElapsed += GetWorld()->GetDeltaSeconds(); if (DriveDebugElapsed < DriveDebugIntervalSeconds) return; DriveDebugElapsed = 0.f;
	UE_LOG(LogTemp, Log, TEXT("[R16HD_AUTO_MOTION] source=%s command=%.2f target=%.1fcm/s actual=%.1fcm/s start=%s end=%s delta=%.2f hit=%d startPenetrating=%d targetActor=%s targetComponent=%s"), IsAutoPickupMotionActive() ? TEXT("auto") : TEXT("manual"), LastAppliedDriveInput, TargetForwardSpeedCmPerSec, CurrentForwardSpeedCmPerSec, *StartLocation.ToString(), *EndLocation.ToString(), FVector::Dist(StartLocation, EndLocation), Hit.bBlockingHit, Hit.bStartPenetrating, *GetNameSafe(Hit.GetActor()), *GetNameSafe(Hit.GetComponent()));
	if (bDrawDriveDebug) { DrawDebugDirectionalArrow(GetWorld(), StartLocation, StartLocation + GetActorForwardVector() * TargetForwardSpeedCmPerSec * .25f, 20.f, Hit.bBlockingHit ? FColor::Red : FColor::Green, false, DriveDebugIntervalSeconds * 1.5f, 0, 2.f); if (Hit.bBlockingHit) DrawDebugSphere(GetWorld(), Hit.ImpactPoint, 18.f, 12, FColor::Red, false, DriveDebugIntervalSeconds * 1.5f); }
}
#if 0 // merged duplicate Tick: replaced below by the single control/capture path
void AAutomatedForklift::Tick(float Dt)
{
	Super::Tick(Dt);
	if (LastObservedVisionDebugViewMode != VisionDebugViewMode)
	{
		if (LastObservedVisionDebugViewMode >= 0 && !bVisionDebugViewChangedByOInput)
		{
			LastVisionDebugViewStatus = FString::Printf(TEXT("non-O mode change %d -> %d at capture cycle %d / vision frame %d"), LastObservedVisionDebugViewMode, VisionDebugViewMode, SensorFrameId, LastVisionFrameNumber);
			UE_LOG(LogTemp, Warning, TEXT("[R16HD_VISION] %s"), *LastVisionDebugViewStatus);
		}
		LastObservedVisionDebugViewMode = VisionDebugViewMode;
		bVisionDebugViewChangedByOInput = false;
	}
	CollisionMeasureDeltaSeconds = FMath::Max(.001f, Dt);

	// Capture/process first, then create automatic commands before the movement
	// integration of this same Tick.  Manual axis callbacks may provide zero
	// every frame; the selected automatic channel remains authoritative only
	// while an automatic state is active.
	if (bPalletSensorCaptureActive && PalletSensorCapture && PalletSensorDepthCapture)
	{
		PalletSensorCaptureElapsed += Dt;
		if (PalletSensorCaptureElapsed >= PalletSensorCaptureIntervalSeconds)
		{
			PalletSensorCaptureElapsed = 0.f;
			// Both captures are issued from the identical carriage pose in this
			// Tick.  ProcessOpeningVision refuses a mismatched frame id/transform.
			++SensorFrameId;
			PalletSensorDepthCapture->SetWorldTransform(PalletSensorCapture->GetComponentTransform(), false, nullptr, ETeleportType::None);
			DepthFrameCameraTransform = PalletSensorCapture->GetComponentTransform();
			DepthFrameTimestampSeconds = GetWorld()->GetTimeSeconds();
			PalletSensorCapture->CaptureScene();
			PalletSensorDepthCapture->CaptureScene();
			if (bRgbExposureSweepActive)
			{
				// ReadPixels in ProcessOpeningVision runs only after this fence.  Without
				// it, a same-Tick read can save the previous EV's RT contents repeatedly.
				RgbExposureSweepCaptureFence.BeginFence();
			}
		}
	}
	ProcessOpeningVision();
	UpdateAutoPickup(Dt);
	const bool bAutoMotion = IsAutoPickupMotionActive();
		LastAppliedDriveInput = bAutoMotion ? AutoDriveInput : DriveInput;
	LastAppliedSteerInput = bAutoMotion ? AutoSteerInput : SteerInput;
	const float Speed = LastAppliedDriveInput >= 0.f ? Motion.ForwardSpeedCmPerSec : Motion.ReverseSpeedCmPerSec;
	TargetForwardSpeedCmPerSec = LastAppliedDriveInput * Speed;

	UpdateNavigation(Dt);
	const float Speed = DriveInput >= 0.f ? Motion.ForwardSpeedCmPerSec : Motion.ReverseSpeedCmPerSec;
	TargetForwardSpeedCmPerSec = DriveInput * Speed;

	const FVector StartLocation = GetActorLocation(); FHitResult DriveHit;
	FVector DriveDelta = GetActorForwardVector() * TargetForwardSpeedCmPerSec * Dt;
	float EarliestPartHit = 1.f;
	for (UBoxComponent* Part : {LeftSupportLegCollision.Get(), RightSupportLegCollision.Get(), LeftMastRailCollision.Get(), RightMastRailCollision.Get(), MastTopCrossbarCollision.Get(), ForkBackrestCollision.Get()})
	{
		FHitResult PartHit;
		if (SweepForkliftPart(Part, DriveDelta, TEXT("drive part sweep"), PartHit)) EarliestPartHit = FMath::Min(EarliestPartHit, PartHit.Time);
	}
	// The chassis root does not cover the raised/extended fork tips. Sweep the
	// real tine shapes against fixed geometry before moving the kinematic body;
	// pallets are intentionally excluded and remain Chaos contact loads.
	for (UBoxComponent* Tine : {LeftForkCollision.Get(), RightForkCollision.Get()})
	{
		FHitResult TineHit;
		if (SweepForkPartAgainstFixedObstacle(Tine, DriveDelta, TEXT("drive fork fixed-obstacle sweep"), TineHit)) EarliestPartHit = FMath::Min(EarliestPartHit, TineHit.Time);
	}
	FHitResult CarriedLoadHit;
	if (SweepCarriedPallet(DriveDelta, TEXT("carried pallet drive sweep"), CarriedLoadHit)) EarliestPartHit = FMath::Min(EarliestPartHit, CarriedLoadHit.Time);
	if (EarliestPartHit < 1.f) DriveDelta *= FMath::Max(0.f, EarliestPartHit - .01f);

	if (!FMath::IsNearlyZero(LastAppliedDriveInput) && EarliestPartHit < 1.f)
	{
		UE_LOG(LogTemp, Warning, TEXT("[R16HD_COLLISION_FIX_V2] Drive sweep reduced: forklift=%s input=%.2f earliestTime=%.3f resultingDelta=%s"), *GetName(), LastAppliedDriveInput, EarliestPartHit, *DriveDelta.ToString());

	if (!FMath::IsNearlyZero(DriveInput) && EarliestPartHit < 1.f)
	{
		UE_LOG(LogTemp, Warning, TEXT("[R16HD_COLLISION_FIX_V2] Drive sweep reduced: forklift=%s input=%.2f earliestTime=%.3f resultingDelta=%s"), *GetName(), DriveInput, EarliestPartHit, *DriveDelta.ToString());

	}
	AddActorWorldOffset(DriveDelta, true, &DriveHit);
	if (DriveHit.bBlockingHit) RecordCollision(TEXT("body root sweep"), BodyCollision, DriveHit, DriveDelta, true);
	const FVector EndLocation = GetActorLocation();
	CurrentForwardSpeedCmPerSec = Dt > SMALL_NUMBER ? FVector::DotProduct((EndLocation - StartLocation) / Dt, GetActorForwardVector()) : 0.f;

	const bool bIsDriving = !FMath::IsNearlyZero(LastAppliedDriveInput); if (bIsDriving && !bWasDriving) LogInitialDriveOverlaps(); if (bIsDriving) EmitDriveDiagnostic(StartLocation, EndLocation, DriveHit); bWasDriving = bIsDriving;
	const float YawDelta = LastAppliedSteerInput * Motion.SteeringRateDegPerSec * Dt;
	LastAutoYawDeltaDeg = IsAutoPickupMotionActive() ? YawDelta : 0.f;
	if (IsAutoPickupMotionActive()) AutoApproachAccumulatedYawDeg += YawDelta;

	const bool bIsDriving = !FMath::IsNearlyZero(DriveInput); if (bIsDriving && !bWasDriving) LogInitialDriveOverlaps(); if (bIsDriving) EmitDriveDiagnostic(StartLocation, EndLocation, DriveHit); bWasDriving = bIsDriving;
	const float YawDelta = SteerInput * Motion.SteeringRateDegPerSec * Dt;

	if (!WouldForkRotationHitFixedObstacle(YawDelta)) AddActorWorldRotation(FRotator(0.f, YawDelta, 0.f));
	// Fork axes are deterministic kinematic controls. Their prediction sweeps
	// use the real separated tine volumes against fixed geometry. The dynamic
	// pallet is intentionally excluded so physical fork contact can lift it.
	ApplyKinematicForkControls(Dt);

	// One GPU render target is shared by the preview HUD and future vision code.
	// No CPU readback is performed in this implementation.
	if (bPalletSensorCaptureActive && PalletSensorCapture)
	{
		PalletSensorCaptureElapsed += Dt;
		if (PalletSensorCaptureElapsed >= PalletSensorCaptureIntervalSeconds)
		{
			PalletSensorCaptureElapsed = 0.f;
			PalletSensorCapture->CaptureScene();
		}
	}
	ProcessOpeningVision();
	UpdateAutoPickup(Dt);
	DrawCollisionDebug();
	DrawPalletSensorDebug();
}
#endif

void AAutomatedForklift::Tick(float Dt)
{
	Super::Tick(Dt);
	if (LastObservedVisionDebugViewMode != VisionDebugViewMode)
	{
		if (LastObservedVisionDebugViewMode >= 0 && !bVisionDebugViewChangedByOInput)
		{
			LastVisionDebugViewStatus = FString::Printf(TEXT("non-O mode change %d -> %d at capture cycle %d / vision frame %d"), LastObservedVisionDebugViewMode, VisionDebugViewMode, SensorFrameId, LastVisionFrameNumber);
			UE_LOG(LogTemp, Warning, TEXT("[R16HD_VISION] %s"), *LastVisionDebugViewStatus);
		}
		LastObservedVisionDebugViewMode = VisionDebugViewMode;
		bVisionDebugViewChangedByOInput = false;
	}

	if (PalletSensorCapture && bCameraPanTiltMount)
	{
		FRotator Desired = PalletSensorRelativeRotation;
		if (RackHeightTarget.IsSet())
		{
			const FBox& Deck = RackHeightTarget.GetValue();
			const FVector Camera = PalletSensorCapture->GetComponentLocation();
			const FVector Target(Camera.X < Deck.GetCenter().X ? Deck.Min.X : Deck.Max.X,
				Deck.GetCenter().Y, Deck.Max.Z + 8.f);
			const FVector LocalDirection = ForkCarriage->GetComponentTransform().InverseTransformVectorNoScale(Target - Camera);
			Desired = LocalDirection.Rotation();
			Desired.Pitch = FMath::Clamp(FRotator::NormalizeAxis(Desired.Pitch), -30.f, 75.f);
			Desired.Yaw = FMath::Clamp(FRotator::NormalizeAxis(Desired.Yaw), -60.f, 60.f);
			Desired.Roll = 0.f;
		}
		PalletSensorCapture->SetRelativeRotation(FMath::RInterpConstantTo(
			PalletSensorCapture->GetRelativeRotation(), Desired, Dt, CameraMountTurnSpeedDegPerSec));
	}

	// RGB-D capture is kept separate from the rear-body LiDAR.  Both pallet
	// captures are requested together before their one vision consumer runs.
	if ((bPalletSensorCaptureActive || RackHeightTarget.IsSet()) && PalletSensorCapture && PalletSensorDepthCapture)
	{
		PalletSensorCaptureElapsed += Dt;
		const bool bSweepCapturePending = bRgbExposureSweepActive && RgbExposureSweepPendingCaptureId > 0;
		const bool bReferenceCapturePending = RgbReferenceCapturePendingId > 0;
		if (PalletSensorCaptureElapsed >= PalletSensorCaptureIntervalSeconds && !bSweepCapturePending && !bReferenceCapturePending)
		{
			PalletSensorCaptureElapsed = 0.f;
			if (bRgbExposureSweepActive)
			{
				static const float SweepBiases[] = {-4.f, -2.f, 0.f, 2.f, 4.f};
				bPalletSensorUseManualExposure = true;
				PalletSensorExposureBias = SweepBiases[FMath::Clamp(RgbExposureSweepStage, 0, UE_ARRAY_COUNT(SweepBiases) - 1)];
				PalletSensorCapture->PostProcessSettings.bOverride_AutoExposureMethod = true;
				PalletSensorCapture->PostProcessSettings.AutoExposureMethod = EAutoExposureMethod::AEM_Manual;
				PalletSensorCapture->PostProcessSettings.bOverride_AutoExposureBias = true;
				PalletSensorCapture->PostProcessSettings.AutoExposureBias = PalletSensorExposureBias;
				PalletSensorCapture->ShowFlags.SetEyeAdaptation(!bUseLegacyRgbCaptureProfile);
			}
			++SensorFrameId;
			RgbCaptureId = SensorFrameId;
			RgbFrameCameraTransform = PalletSensorCapture->GetComponentTransform();
			PalletSensorDepthCapture->SetWorldTransform(RgbFrameCameraTransform, false, nullptr, ETeleportType::None);
			DepthCaptureId = SensorFrameId;
			DepthFrameCameraTransform = PalletSensorDepthCapture->GetComponentTransform();
			LastRgbDepthCapturePositionDeltaCm = FVector::Dist(RgbFrameCameraTransform.GetLocation(), DepthFrameCameraTransform.GetLocation());
			LastRgbDepthCaptureRotationDeltaDeg = RgbFrameCameraTransform.GetRotation().AngularDistance(DepthFrameCameraTransform.GetRotation()) * (180.f / PI);
			DepthFrameTimestampSeconds = GetWorld()->GetTimeSeconds();
			LastRgbCaptureSettings = FString::Printf(
				TEXT("RGB capture cycle %d: source=%d target=%s fmt=%d gamma=%.2f linear=%d blend=%.2f method=%d bias=%.2f EV100=%.1f..%.1f speeds=%.1f/%.1f physicalOverride=%d physical=%d eyeAdapt=%d FOV=%.1f %dx%d"),
				SensorFrameId, static_cast<int32>(PalletSensorCapture->CaptureSource),
				PalletSensorCapture->TextureTarget == PalletSensorRenderTarget ? TEXT("RGB") : TEXT("OTHER"),
				static_cast<int32>(PalletSensorRenderTarget->GetFormat()), PalletSensorRenderTarget->TargetGamma,
				PalletSensorRenderTarget->bForceLinearGamma, PalletSensorCapture->PostProcessBlendWeight,
				static_cast<int32>(PalletSensorCapture->PostProcessSettings.AutoExposureMethod), PalletSensorCapture->PostProcessSettings.AutoExposureBias,
				PalletSensorCapture->PostProcessSettings.AutoExposureMinBrightness, PalletSensorCapture->PostProcessSettings.AutoExposureMaxBrightness,
				PalletSensorCapture->PostProcessSettings.AutoExposureSpeedUp, PalletSensorCapture->PostProcessSettings.AutoExposureSpeedDown,
				PalletSensorCapture->PostProcessSettings.bOverride_AutoExposureApplyPhysicalCameraExposure,
				PalletSensorCapture->PostProcessSettings.AutoExposureApplyPhysicalCameraExposure,
				bUseLegacyRgbCaptureProfile ? 0 : 1, PalletSensorCapture->FOVAngle,
				PalletSensorRenderTarget->SizeX, PalletSensorRenderTarget->SizeY);
			if (bRgbExposureSweepActive) RgbExposureSweepPendingCaptureId = SensorFrameId;
			if (RgbReferenceCapturePendingId == 0) RgbReferenceCapturePendingId = SensorFrameId;
			PalletSensorCapture->CaptureScene();
			PalletSensorDepthCapture->CaptureScene();

			if (bRgbExposureSweepActive || RgbReferenceCapturePendingId > 0)
			{
				RgbExposureSweepCaptureFence.BeginFence();
			}
		}
	}
	ProcessOpeningVision();
	UpdateAutoPickup(Dt);
	UpdateSupportedLoadState();
	CollisionSafetyStopRemainingSeconds = FMath::Max(0.f, CollisionSafetyStopRemainingSeconds - Dt);
	bImpactSafetyStopActive = CollisionSafetyStopRemainingSeconds > 0.f;
	if (bImpactSafetyStopActive)
	{
		StopNavigation();
		if (IsAutoPickupMotionActive()) CancelAutoPickup(TEXT("충돌 감지: 안전 정지"), true);
		DriveInput = SteerInput = LiftInput = ReachInput = SideShiftInput = 0.f;
		CurrentForwardSpeedCmPerSec = TargetForwardSpeedCmPerSec = CurrentYawRateDegPerSec = 0.f;
		NavigationStatus = TEXT("충돌 감지: 안전 정지");
	}
	if (bChassisRolloverActive)
	{
		UpdateChassisRollover(Dt);
		DrawCollisionDebug();
		DrawPalletSensorDebug();
		return;
	}
	if (bChassisTippedOver)
	{
		DrawCollisionDebug();
		DrawPalletSensorDebug();
		return;
	}
	const bool bRackDropTick = RackDropPhase != ERackDropPhase::Idle;
	if (bImpactSafetyStopActive) return;
	if (bRackDropTick)
		UpdateRackDrop(Dt);
	else
	{
		UpdateRackHeight(Dt);
		UpdateTransportAutomation(Dt);
		if (!IsAutoPickupMotionActive() && TransportPhase == ETransportPhase::None) UpdateNavigation(Dt);
	}

	const bool bAutoMotion = IsAutoPickupMotionActive();
	const bool bPickupFineSteering = AutoPickupState == EAutoPickupState::Approaching || AutoPickupState == EAutoPickupState::Aligning || (AutoPickupState == EAutoPickupState::Detecting && bDetectionBackoutActive);
	const bool bAutomatedSteering = bAutoMotion || bNavigationActive;
	// The restored controller still writes the original command fields.  Prefer
	// the dedicated automatic channels when present, otherwise consume those
	// legacy automatic values only while the state machine owns motion.
	if (TransportCoordinator) TransportCoordinator->ApplyChargingInterlock();
	LastAppliedDriveInput = bAutoMotion ? (!FMath::IsNearlyZero(AutoDriveInput) ? AutoDriveInput : DriveInput) : DriveInput;
	LastAppliedSteerInput = bAutoMotion ? (!FMath::IsNearlyZero(AutoSteerInput) ? AutoSteerInput : SteerInput) : SteerInput;
	LastAppliedLiftInput = bAutoMotion ? (!FMath::IsNearlyZero(AutoLiftInput) ? AutoLiftInput : LiftInput) : LiftInput;
	LastAppliedReachInput = bAutoMotion ? (!FMath::IsNearlyZero(AutoReachInput) ? AutoReachInput : ReachInput) : ReachInput;
	LastAppliedSideShiftInput = bAutoMotion ? (!FMath::IsNearlyZero(AutoSideShiftInput) ? AutoSideShiftInput : SideShiftInput) : SideShiftInput;
	if (bManualEmergencyStopActive)
		LastAppliedDriveInput = LastAppliedSteerInput = LastAppliedLiftInput = LastAppliedReachInput = LastAppliedSideShiftInput = 0.f;
	const float Speed = (LastAppliedDriveInput >= 0.f ? Motion.ForwardSpeedCmPerSec : Motion.ReverseSpeedCmPerSec) * CurrentDriveSpeedMultiplier;
	float RequestedSpeedCmPerSec = LastAppliedDriveInput * Speed;
	RequestedSpeedCmPerSec = ApplyFactorySafetyInterlocks(RequestedSpeedCmPerSec, Dt);
	const float PreviousForwardSpeedCmPerSec = CurrentForwardSpeedCmPerSec;
	const float GripAccelerationLimitCmPerSec2 = FMath::Max(1.f, GroundFrictionCoefficient * 980.f);
	float LoadGripAccelerationLimitCmPerSec2 = BIG_NUMBER;
	for (const TWeakObjectPtr<AActor>& WeakLoad : SupportedLoadActors)
	{
		const AActor* Load = WeakLoad.Get();
		float SurfaceFriction = 1.f;
		if (const APallet* Pallet = Cast<APallet>(Load)) SurfaceFriction = Pallet->GetSurfaceFriction();
		else if (const AWoodPallet* WoodPallet = Cast<AWoodPallet>(Load)) SurfaceFriction = WoodPallet->GetSurfaceFriction();
		LoadGripAccelerationLimitCmPerSec2 = FMath::Min(LoadGripAccelerationLimitCmPerSec2,
			FMath::Max(1.f, .75f * ForkLoadFrictionCoefficient * SurfaceFriction * 980.f));
	}
	const bool bDirectionChange = RequestedSpeedCmPerSec * PreviousForwardSpeedCmPerSec < 0.f;
	const bool bBrakingOrReversing = FMath::Abs(RequestedSpeedCmPerSec) < FMath::Abs(PreviousForwardSpeedCmPerSec) || bDirectionChange;
	const float IntegrationTargetSpeedCmPerSec = bDirectionChange ? 0.f : RequestedSpeedCmPerSec;
	const float AccelerationLimitCmPerSec2 = FMath::Min(
		bBrakingOrReversing ? BrakeDecelerationCmPerSec2 : (bIsLoaded ? LoadedAccelerationCmPerSec2 : UnloadedAccelerationCmPerSec2),
		FMath::Min(GripAccelerationLimitCmPerSec2, LoadGripAccelerationLimitCmPerSec2));
	float CandidateSpeedCmPerSec = FMath::FInterpConstantTo(PreviousForwardSpeedCmPerSec, IntegrationTargetSpeedCmPerSec, Dt, AccelerationLimitCmPerSec2);
	const float LongitudinalAccelerationCmPerSec2 = Dt > SMALL_NUMBER ? (CandidateSpeedCmPerSec - PreviousForwardSpeedCmPerSec) / Dt : 0.f;
	const float WheelbaseCm = FMath::Max(1.f, Dimensions.WheelbaseCm);
	const float MaxSteerAngleRad = FMath::Atan(WheelbaseCm / FMath::Max(1.f, Motion.AutoFrontTurningRadiusCm));
	const float CandidateSteerAngleRad = LastAppliedSteerInput * MaxSteerAngleRad;
	float CandidateYawRateRadPerSec = CandidateSpeedCmPerSec / WheelbaseCm * FMath::Tan(CandidateSteerAngleRad);
	const float MaxYawRateRadPerSec = FMath::DegreesToRadians(Motion.SteeringRateDegPerSec);
	CandidateYawRateRadPerSec = FMath::Clamp(CandidateYawRateRadPerSec, -MaxYawRateRadPerSec, MaxYawRateRadPerSec);
	const float StabilityMultiplier = ComputeStabilitySpeedMultiplier(LongitudinalAccelerationCmPerSec2, CandidateSpeedCmPerSec * CandidateYawRateRadPerSec);
	CurrentDriveSpeedMultiplier = FMath::Min(CurrentDriveSpeedMultiplier, StabilityMultiplier);
	if (BeginChassisRolloverIfNeeded())
	{
		LastAppliedDriveInput = LastAppliedSteerInput = LastAppliedLiftInput = LastAppliedReachInput = LastAppliedSideShiftInput = 0.f;
		UpdateChassisRollover(Dt);
		DrawCollisionDebug();
		DrawPalletSensorDebug();
		return;
	}
	const bool bOutsideSupportPolygon = bStabilityLimitActive && CurrentStabilityMarginCm <= 0.f;
	if (bOutsideSupportPolygon) LastAppliedSteerInput = 0.f;
	TargetForwardSpeedCmPerSec = (bDirectionChange || bOutsideSupportPolygon) ? 0.f : RequestedSpeedCmPerSec * StabilityMultiplier;
	const float FinalAccelerationLimit = bOutsideSupportPolygon ? FMath::Min(BrakeDecelerationCmPerSec2, GripAccelerationLimitCmPerSec2) : AccelerationLimitCmPerSec2;
	CurrentForwardSpeedCmPerSec = FMath::FInterpConstantTo(PreviousForwardSpeedCmPerSec, TargetForwardSpeedCmPerSec, Dt, FinalAccelerationLimit);

	const FVector StartLocation = GetActorLocation();
	FHitResult DriveHit;
	FVector DriveDelta = GetActorForwardVector() * CurrentForwardSpeedCmPerSec * Dt;
	float EarliestPartHit = 1.f;
	for (UBoxComponent* Part : {LeftSupportLegCollision.Get(), RightSupportLegCollision.Get(), LeftMastRailCollision.Get(), RightMastRailCollision.Get(), MastTopCrossbarCollision.Get(), ForkBackrestCollision.Get()})
	{
		FHitResult PartHit;
		if (SweepForkliftPart(Part, DriveDelta, TEXT("drive part sweep"), PartHit)) EarliestPartHit = FMath::Min(EarliestPartHit, PartHit.Time);
	}
	FHitResult BodySweepHit;
	if (SweepForkliftBody(DriveDelta, TEXT("body root sweep"), BodySweepHit)) EarliestPartHit = FMath::Min(EarliestPartHit, BodySweepHit.Time);
	for (UBoxComponent* Tine : {LeftForkCollision.Get(), RightForkCollision.Get()})
	{
		FHitResult TineHit;
		if (SweepForkPartAgainstFixedObstacle(Tine, DriveDelta, TEXT("drive fork fixed-obstacle sweep"), TineHit)) EarliestPartHit = FMath::Min(EarliestPartHit, TineHit.Time);
	}
	FHitResult CarriedLoadHit;
	if (SweepCarriedPallet(DriveDelta, TEXT("carried pallet drive sweep"), CarriedLoadHit)) EarliestPartHit = FMath::Min(EarliestPartHit, CarriedLoadHit.Time);
	if (EarliestPartHit < 1.f) DriveDelta *= FMath::Max(0.f, EarliestPartHit - .01f);
	DriveHit = BodySweepHit;
	AddActorWorldOffset(DriveDelta, false);
	const FVector EndLocation = GetActorLocation();
	CurrentForwardSpeedCmPerSec = Dt > SMALL_NUMBER ? FVector::DotProduct((EndLocation - StartLocation) / Dt, GetActorForwardVector()) : 0.f;
	const bool bIsDriving = !FMath::IsNearlyZero(LastAppliedDriveInput);
	if (bIsDriving && !bWasDriving) LogInitialDriveOverlaps();
	if (bIsDriving) EmitDriveDiagnostic(StartLocation, EndLocation, DriveHit);
	bWasDriving = bIsDriving;
	const float ActualSteerAngleRad = LastAppliedSteerInput * MaxSteerAngleRad;
	const float PreviousYawRateDegPerSec = CurrentYawRateDegPerSec;
	float TargetYawRateDegPerSec = FMath::RadiansToDegrees(CurrentForwardSpeedCmPerSec / WheelbaseCm * FMath::Tan(ActualSteerAngleRad));
	TargetYawRateDegPerSec = FMath::Clamp(TargetYawRateDegPerSec, -Motion.SteeringRateDegPerSec, Motion.SteeringRateDegPerSec);
	const float YawAccelerationLimit = SupportedLoadActors.IsEmpty() ? SteeringAccelerationDegPerSec2 : SteeringAccelerationDegPerSec2 * .35f;
	CurrentYawRateDegPerSec = FMath::FInterpConstantTo(CurrentYawRateDegPerSec, TargetYawRateDegPerSec, Dt, YawAccelerationLimit);
	if (FMath::Abs(CurrentForwardSpeedCmPerSec) < .5f) CurrentYawRateDegPerSec = 0.f;
	const float YawDelta = CurrentYawRateDegPerSec * Dt;
	LastAutoYawDeltaDeg = bAutoMotion ? YawDelta : 0.f;
	if (bAutoMotion) AutoApproachAccumulatedYawDeg += YawDelta;
	if (!WouldForkRotationHitFixedObstacle(YawDelta)) AddActorWorldRotation(FRotator(0.f, YawDelta, 0.f));
	const float ActualLongitudinalAcceleration = Dt > SMALL_NUMBER
		? (CurrentForwardSpeedCmPerSec - PreviousForwardSpeedCmPerSec) / Dt : 0.f;
	const float ActualYawRateRadPerSec = FMath::DegreesToRadians(CurrentYawRateDegPerSec);
	const float ActualYawAccelerationRadPerSec2 = Dt > SMALL_NUMBER
		? FMath::DegreesToRadians(CurrentYawRateDegPerSec - PreviousYawRateDegPerSec) / Dt : 0.f;
	const FVector TruckLinearAcceleration = GetActorForwardVector() * ActualLongitudinalAcceleration
		+ GetActorRightVector() * CurrentForwardSpeedCmPerSec * ActualYawRateRadPerSec;
	ApplySupportedLoadInertialForces(TruckLinearAcceleration, ActualYawRateRadPerSec, ActualYawAccelerationRadPerSec2);
	ApplyKinematicForkControls(Dt);
	if (bRackDropTick) DriveInput = SteerInput = LiftInput = ReachInput = SideShiftInput = 0.f;
	DrawCollisionDebug();
	DrawPalletSensorDebug();
}
