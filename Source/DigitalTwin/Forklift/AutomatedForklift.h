// R 16 HD automated config. 4 - dimensional digital twin.
#pragma once

#include "CoreMinimal.h"
#include "RenderCommandFence.h"
#include "GameFramework/Pawn.h"
#include "AutomatedForklift.generated.h"

class UBoxComponent;
class UCameraComponent;
class USpringArmComponent;
class UInputComponent;
class UStaticMeshComponent;
class USceneComponent;
class UPrimitiveComponent;
class USceneCaptureComponent2D;
class UTextureRenderTarget2D;
class UPhysicsConstraintComponent;
class UPhysicalMaterial;
class UForkliftNavigationSensorComponent;
class UForkliftTransportComponent;
class AForkliftSafetyZone;
class AFactoryTrafficTestCart;
class AForkliftFleetManager;

class APallet;

UENUM()
enum class EAutoPickupState : uint8 { Idle, Detecting, Approaching, Aligning, Inserting, Lifting, Complete, Stopped, Failed };

class UForkliftSlamComponent;


/** Pixel-space result from the existing pallet sensor render target. */
USTRUCT()
struct FOpeningDetection
{
	GENERATED_BODY()
	bool bValid = false;
	FVector2D LeftCenter = FVector2D::ZeroVector, RightCenter = FVector2D::ZeroVector;
	FVector2D LeftExtent = FVector2D::ZeroVector, RightExtent = FVector2D::ZeroVector;
	float Confidence = 0.f, TimestampSeconds = -BIG_NUMBER;
	float EstimatedDistanceCm = 0.f, EstimatedLateralCm = 0.f;

	/** RGB-D results: SceneDepth is optical-axis Z in cm; ray distance is derived. */
	bool bDepthValid = false;
	/** The pair has a usable front-depth measurement and agrees with its RGB
	 * geometry closely enough to update the automatic-pickup target.  This is
	 * intentionally separate from bDepthValid: a measurable distant shelf can
	 * be a valid RGB-D candidate without being a safe control target. */
	bool bControlEligible = false;
	float MonocularDistanceCm = 0.f, FrontOpticalDepthCm = 0.f, FrontRayDistanceCm = 0.f;
	float EstimatedHeightCm = 0.f, FrontYawErrorRad = 0.f, DepthOpeningContrastCm = 0.f;
	/** Measured front-plane opening centre in the *current* ForkCarriage frame.
	 * This includes the live lift/reach/side-shift transform and is therefore
	 * never corrected a second time by a control-axis value. */
	FVector OpeningCenterInForkCm = FVector::ZeroVector;
	float MeasuredOpeningHeightCm = 0.f, MeasuredOpeningWidthCm = 0.f;
	/** Per-opening RGB-D reconstruction.  Height alignment intersects these two
	 * measured aperture ranges; it does not rely on their averaged pixel height. */
	FVector LeftOpeningCenterInForkCm = FVector::ZeroVector;
	FVector RightOpeningCenterInForkCm = FVector::ZeroVector;
	float LeftMeasuredOpeningHeightCm = 0.f, RightMeasuredOpeningHeightCm = 0.f;
	float LeftMeasuredOpeningWidthCm = 0.f, RightMeasuredOpeningWidthCm = 0.f;

};

/** HUD-only diagnostics for a connected dark region from the real sensor image. */
USTRUCT()
struct FVisionCandidateDebug
{
	GENERATED_BODY()
	FVector2D Center = FVector2D::ZeroVector;
	FVector2D Extent = FVector2D::ZeroVector;
	int32 Area = 0;
	bool bSelected = false;
	bool bTouchesSearchBoundary = false;
	FString Reason;
};

/** All dimensions use Unreal centimetres (the source specification is mm / m). */
USTRUCT(BlueprintType)
struct FForkliftDimensions
{
	GENERATED_BODY()

	// Verified specification values: 2,659 mm, 1,290 / 1,570 mm, 1,453 mm.
	UPROPERTY(EditAnywhere, Category="R16 HD|Verified dimensions") float OverallLengthCm = 265.9f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Verified dimensions") float BodyWidthCm = 129.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Verified dimensions") float MaximumWidthCm = 157.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Verified dimensions") float WheelbaseCm = 145.3f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Verified dimensions") float ForkThicknessCm = 4.5f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Verified dimensions") float ForkWidthCm = 10.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Verified dimensions") float ForkLengthCm = 115.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Verified dimensions") float ForkSideShiftCm = 8.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Verified dimensions") float ReachTravelCm = 39.3f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Verified wheel layout") float DriveWheelRadiusCm = 18.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Verified wheel layout") float DriveWheelWidthCm = 13.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Verified wheel layout") float LoadWheelRadiusCm = 14.25f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Verified wheel layout") float LoadWheelWidthCm = 10.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Verified wheel layout") float DriveWheelXcm = -72.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Verified wheel layout") float LoadWheelLateralOffsetCm = 64.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Verified capacity") float RatedLoadKg = 1600.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Verified capacity") float LoadCenterCm = 60.0f;

	// TEMP: exact values were not supplied in the available specification/table.
	UPROPERTY(EditAnywhere, Category="R16 HD|TEMP - confirm from drawing") float BodyHeightCm = 95.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|TEMP - confirm from drawing") float WheelRadiusCm = 18.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|TEMP - confirm from drawing") float WheelWidthCm = 12.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|TEMP - confirm from drawing") float MaximumLiftHeightCm = 500.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|TEMP - confirm from drawing") float MastWidthCm = 90.0f;
};

USTRUCT(BlueprintType)
struct FForkliftMotionSettings
{
	GENERATED_BODY()

	// Converted from m/s to cm/s; these are the source specification values.
	UPROPERTY(EditAnywhere, Category="R16 HD|Motion") float ForwardSpeedCmPerSec = 195.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Motion") float ReverseSpeedCmPerSec = 75.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Motion") float LoadedLiftSpeedCmPerSec = 52.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Motion") float UnloadedLiftSpeedCmPerSec = 66.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Motion") float LoadedLowerSpeedCmPerSec = 55.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Motion") float UnloadedLowerSpeedCmPerSec = 44.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Motion") float ReachSpeedCmPerSec = 20.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Motion") float SideShiftSpeedCmPerSec = 10.0f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Motion") float AutoFrontTurningRadiusCm = 180.8f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Motion") float AutoRearTurningRadius800Cm = 113.7f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Motion") float AutoRearTurningRadius1000Cm = 118.4f;
	UPROPERTY(EditAnywhere, Category="R16 HD|Motion") float AutoRearTurningRadius1200Cm = 118.4f;
	UPROPERTY(EditAnywhere, Category="R16 HD|TEMP - control feel") float SteeringRateDegPerSec = 60.0f;
};

/** C++ only, mesh-replaceable reach-truck proxy. Visual meshes never own collision. */
UCLASS()
class DIGITALTWIN_API AAutomatedForklift : public APawn
{
	GENERATED_BODY()

public:
	AAutomatedForklift();
	UPROPERTY(VisibleAnywhere, Category="Transport") TObjectPtr<UForkliftTransportComponent> TransportCoordinator;
	virtual void Tick(float DeltaSeconds) override;
	virtual void SetupPlayerInputComponent(UInputComponent* PlayerInputComponent) override;

	/** Geometry and travel limits; enter centimetres. */
	UPROPERTY(EditAnywhere, Category="R16 HD") FForkliftDimensions Dimensions;
	/** Rates and turning radii; enter cm/s and cm. */
	UPROPERTY(EditAnywhere, Category="R16 HD") FForkliftMotionSettings Motion;
	UPROPERTY(EditAnywhere, Category="R16 HD") bool bIsLoaded = false;
	/** The speed multiplier at RatedLoadKg.  Load is measured from the C++ Chaos pallet actors on the forks. */
	UPROPERTY(EditAnywhere, Category="Load response", meta=(ClampMin="0.2", ClampMax="1.0")) float RatedLoadSpeedMultiplier = .72f;
	/** Simulation safety tuning: reduce travel speed as a supported load is raised or reached out. */
	UPROPERTY(EditAnywhere, Category="Load safety", meta=(ClampMin="0.0")) float LoadedSafeTravelForkHeightCm = 45.f;
	UPROPERTY(EditAnywhere, Category="Load safety", meta=(ClampMin="0.2", ClampMax="1.0")) float LoadedTravelSpeedAtMaxLiftMultiplier = .4f;
	UPROPERTY(EditAnywhere, Category="Load safety", meta=(ClampMin="0.2", ClampMax="1.0")) float LoadedTravelSpeedAtFullReachMultiplier = .6f;
	/** Over-capacity loads can still be lowered/retracted, but cannot be lifted or extended farther. */
	UPROPERTY(EditAnywhere, Category="Load safety", meta=(ClampMin="0.1", ClampMax="1.0")) float OverCapacityTravelSpeedMultiplier = .25f;
	UPROPERTY(VisibleAnywhere, Category="Load safety") bool bOverRatedCapacity = false;
	/** Approximate planar chassis physics. Values are simulation tuning, not vehicle certification data. */
	UPROPERTY(EditAnywhere, Category="Chassis physics", meta=(ClampMin="1.0")) float UnloadedAccelerationCmPerSec2 = 140.f;
	UPROPERTY(EditAnywhere, Category="Chassis physics", meta=(ClampMin="1.0")) float LoadedAccelerationCmPerSec2 = 90.f;
	UPROPERTY(EditAnywhere, Category="Chassis physics", meta=(ClampMin="1.0")) float BrakeDecelerationCmPerSec2 = 220.f;
	UPROPERTY(EditAnywhere, Category="Chassis physics", meta=(ClampMin="1.0")) float SteeringAccelerationDegPerSec2 = 180.f;
	UPROPERTY(EditAnywhere, Category="Chassis physics", meta=(ClampMin="0.1", ClampMax="1.5")) float GroundFrictionCoefficient = .7f;
	UPROPERTY(EditAnywhere, Category="Stability", meta=(ClampMin="1.0")) float StabilitySpeedReductionMarginCm = 20.f;
	UPROPERTY(VisibleAnywhere, Category="Stability") float CurrentStabilityMarginCm = 0.f;
	UPROPERTY(VisibleAnywhere, Category="Stability") bool bStabilityLimitActive = false;
	/** Apply a gravity-driven chassis tip when the combined centre of mass passes outside the three-wheel support polygon. */
	UPROPERTY(EditAnywhere, Category="Stability|Rollover") bool bEnableChassisRollover = true;
	UPROPERTY(EditAnywhere, Category="Stability|Rollover", meta=(ClampMin="5.0", ClampMax="89.0")) float MaximumRolloverAngleDeg = 78.f;
	UPROPERTY(EditAnywhere, Category="Stability|Rollover", meta=(ClampMin="0.0", ClampMax="10.0")) float RolloverAngularDamping = 1.5f;
	UPROPERTY(VisibleAnywhere, Category="Stability|Rollover") bool bChassisRolloverActive = false;
	UPROPERTY(VisibleAnywhere, Category="Stability|Rollover") bool bChassisTippedOver = false;
	UPROPERTY(VisibleAnywhere, Category="Stability|Rollover") float ChassisRolloverAngleDeg = 0.f;
	/** Fork-to-load friction multiplier; Chaos combines this with the pallet's surface friction. */
	UPROPERTY(EditAnywhere, Category="Load handling|Physics", meta=(ClampMin="0.0", ClampMax="1.5")) float ForkLoadFrictionCoefficient = .65f;
	UPROPERTY(VisibleAnywhere, Category="Load handling|Physics") bool bSupportedLoadSlipRisk = false;
	UPROPERTY(VisibleAnywhere, Category="Load handling|Physics") float SupportedLoadAccelerationCmPerSec2 = 0.f;
	/** Impact thresholds use estimated impulse in N*s from closing speed and effective truck/load mass. */
	UPROPERTY(EditAnywhere, Category="Collision safety", meta=(ClampMin="0.0")) float ImpactWarningImpulseNs = 250.f;
	UPROPERTY(EditAnywhere, Category="Collision safety", meta=(ClampMin="0.0")) float ImpactStopImpulseNs = 1200.f;
	UPROPERTY(EditAnywhere, Category="Collision safety", meta=(ClampMin="0.0")) float ImpactLoadEjectImpulseNs = 4500.f;
	UPROPERTY(EditAnywhere, Category="Collision safety", meta=(ClampMin="0.1", ClampMax="10.0")) float ImpactStopDurationSeconds = 1.25f;
	UPROPERTY(EditAnywhere, Category="Collision safety", meta=(ClampMin="0.0", ClampMax="1.0")) float ImpactLoadTransferFraction = .35f;
	UPROPERTY(VisibleAnywhere, Category="Collision safety") float LastEstimatedImpactImpulseNs = 0.f;
	UPROPERTY(VisibleAnywhere, Category="Collision safety") FString LastCollisionSeverity = TEXT("None");
	UPROPERTY(VisibleAnywhere, Category="Collision safety") bool bImpactSafetyStopActive = false;
	UPROPERTY(VisibleAnywhere, Category="Collision safety") bool bImpactLoadEjectTriggered = false;
	/** Simulation traffic interlock tuning; values are not industrial safety certification data. */
	UPROPERTY(EditAnywhere, Category="Factory safety", meta=(ClampMin="0.0", ClampMax="500.0")) float SafetyStoppingMarginCm = 120.f;
	UPROPERTY(EditAnywhere, Category="Factory safety", meta=(ClampMin="0.0", ClampMax="200.0")) float SafetyStaticClearanceCm = 40.f;
	UPROPERTY(EditAnywhere, Category="Factory safety", meta=(ClampMin="0.0", ClampMax="100.0")) float SafetyFootprintMarginCm = 20.f;
	UPROPERTY(EditAnywhere, Category="Factory safety", meta=(ClampMin="0.0", ClampMax="1.0")) float SafetyReactionTimeSeconds = .3f;
	UPROPERTY(EditAnywhere, Category="Factory safety", meta=(ClampMin="0.0", ClampMax="3.0")) float SafetyClearPathHoldSeconds = .75f;
	UPROPERTY(VisibleAnywhere, Category="Factory safety") bool bManualEmergencyStopActive = false;
	UPROPERTY(VisibleAnywhere, Category="Factory safety") FString SafetyInterlockStatus = TEXT("안전 감시 대기");
	UPROPERTY(EditAnywhere, Category="Drive debug") bool bEnableDriveDebug = false;
	UPROPERTY(EditAnywhere, Category="Drive debug", meta=(ClampMin="0.05")) float DriveDebugIntervalSeconds = 0.25f;
	UPROPERTY(EditAnywhere, Category="Drive debug") bool bDrawDriveDebug = false;
	UPROPERTY(VisibleAnywhere, Category="Collision debug") bool bCollisionDebugVisible = false;
	UPROPERTY(EditAnywhere, Category="Collision debug") bool bEnableCollisionDebugHeartbeatLog = false;
	/** Contact-based automatic lift: each tine tip must enter this far into its own pallet opening. */
	UPROPERTY(EditAnywhere, Category="Pallet support", meta=(ClampMin="1.0", ClampMax="100.0")) float MinimumPalletSupportInsertionCm = 45.f;
	UPROPERTY(EditAnywhere, Category="Pallet support", meta=(ClampMin="0.01", ClampMax="5.0")) float PalletSupportContactToleranceCm = 1.0f;
	/** Chaos tuning values (TEMP: simulation tuning, not R16HD specifications). */
	UPROPERTY(EditAnywhere, Category="Chaos|TEMP tuning") float ChassisMassKg = 2200.f;
	UPROPERTY(EditAnywhere, Category="Chaos|TEMP tuning") float DriveForceNewton = 180000.f;
	UPROPERTY(EditAnywhere, Category="Chaos|TEMP tuning") float SteeringTorque = 550000.f;
	UPROPERTY(EditAnywhere, Category="Chaos|TEMP tuning") float ConstraintStiffness = 180000.f;
	UPROPERTY(EditAnywhere, Category="Chaos|TEMP tuning") float ConstraintDamping = 18000.f;
	UPROPERTY(EditAnywhere, Category="Chaos|TEMP tuning") float ConstraintForceLimit = 1000000.f;
	/** Simulation estimates, not manufacturer mass/inertia data. */
	UPROPERTY(EditAnywhere, Category="Chaos|TEMP tuning") float LiftAssemblyMassKg = 300.f;
	UPROPERTY(EditAnywhere, Category="Chaos|TEMP tuning") float ReachAssemblyMassKg = 140.f;
	UPROPERTY(EditAnywhere, Category="Chaos|TEMP tuning") float ForkCarrierAssemblyMassKg = 110.f;
	/** Simulation limit for the current visual model, not an R16HD manufacturer specification. */
	UPROPERTY(EditAnywhere, Category="Chaos|Lift reference") float MaximumForkTopHeightAboveGroundCm = 450.f;
	/** Actor-local ground plane. It is derived from the body bottom and the existing 2cm floor clearance; never from world Z. */
	UPROPERTY(VisibleAnywhere, Category="Chaos|Lift reference") float GroundReferenceLocalZcm = -49.5f;
	UPROPERTY(VisibleAnywhere, Category="Chaos|Lift reference") float LowestForkTopHeightAboveGroundCm = 0.f;
	UPROPERTY(VisibleAnywhere, Category="Chaos|Lift reference") float RequiredLiftStrokeCm = 500.f;

	// Replace a visual's Static Mesh without changing the collision / kinematic components below.
	UPROPERTY(VisibleAnywhere, Category="Replaceable visual slots") TObjectPtr<UStaticMeshComponent> BodyVisual;
	UPROPERTY(VisibleAnywhere, Category="Replaceable visual slots") TObjectPtr<UStaticMeshComponent> MastOuterVisual;
	UPROPERTY(VisibleAnywhere, Category="Replaceable visual slots") TObjectPtr<UStaticMeshComponent> MastInnerVisual;
	UPROPERTY(VisibleAnywhere, Category="Replaceable visual slots") TObjectPtr<UStaticMeshComponent> MastLiftVisual;

	UPROPERTY(VisibleAnywhere, Category="Replaceable visual slots") TObjectPtr<UStaticMeshComponent> LeftForkVisual;
	UPROPERTY(VisibleAnywhere, Category="Replaceable visual slots") TObjectPtr<UStaticMeshComponent> RightForkVisual;
	UPROPERTY(VisibleAnywhere, Category="Replaceable visual slots") TObjectPtr<UStaticMeshComponent> UnderframeVisual;
	UPROPERTY(VisibleAnywhere, Category="Replaceable visual slots") TObjectPtr<UStaticMeshComponent> DriveWheelVisual;
	UPROPERTY(VisibleAnywhere, Category="Replaceable visual slots") TObjectPtr<UStaticMeshComponent> LeftLoadWheelVisual;
	UPROPERTY(VisibleAnywhere, Category="Replaceable visual slots") TObjectPtr<UStaticMeshComponent> RightLoadWheelVisual;
	UPROPERTY(VisibleAnywhere, Category="Replaceable visual slots") TObjectPtr<UStaticMeshComponent> ReachVisual;
	UPROPERTY(VisibleAnywhere, Category="Replaceable visual slots") TObjectPtr<UStaticMeshComponent> ForkCarriageVisual;

	UPROPERTY(VisibleAnywhere, Category="Collision") TObjectPtr<UBoxComponent> BodyCollision;
	UPROPERTY(VisibleAnywhere, Category="Collision") TObjectPtr<UBoxComponent> ForkCollision;
	UPROPERTY(VisibleAnywhere, Category="Collision") TObjectPtr<UBoxComponent> LeftForkCollision;
	UPROPERTY(VisibleAnywhere, Category="Collision") TObjectPtr<UBoxComponent> RightForkCollision;
	UPROPERTY(VisibleAnywhere, Category="Collision") TObjectPtr<UBoxComponent> LeftSupportLegCollision;
	UPROPERTY(VisibleAnywhere, Category="Collision") TObjectPtr<UBoxComponent> RightSupportLegCollision;
	/** Fixed, physical mast envelope.  Visual mast meshes deliberately have no
	 * collision, so these rails prevent dynamic pallets/cargo from passing
	 * through the two upright steel members. */
	UPROPERTY(VisibleAnywhere, Category="Collision") TObjectPtr<UBoxComponent> LeftMastRailCollision;
	UPROPERTY(VisibleAnywhere, Category="Collision") TObjectPtr<UBoxComponent> ForkBackrestCollision;
	UPROPERTY(VisibleAnywhere, Category="Collision") TObjectPtr<UBoxComponent> RightMastRailCollision;
	UPROPERTY(VisibleAnywhere, Category="Collision") TObjectPtr<UBoxComponent> MastTopCrossbarCollision;
	/** Query-only self-occluders used by the LiDAR; they never participate in vehicle physics. */
	UPROPERTY(VisibleAnywhere, Category="LiDAR") TObjectPtr<UBoxComponent> LidarBodyOccluder;
	UPROPERTY(VisibleAnywhere, Category="LiDAR") TObjectPtr<UBoxComponent> LidarMastOccluder;

	UPROPERTY(VisibleAnywhere, Category="SLAM") TObjectPtr<UForkliftSlamComponent> SlamComponent;

	UPROPERTY(VisibleAnywhere, Category="Chaos") TObjectPtr<UBoxComponent> LiftPhysicsBody;
	UPROPERTY(VisibleAnywhere, Category="Chaos") TObjectPtr<UBoxComponent> ReachPhysicsBody;
	UPROPERTY(VisibleAnywhere, Category="Chaos") TObjectPtr<UBoxComponent> ForkPhysicsBody;
	UPROPERTY(VisibleAnywhere, Category="Chaos") TObjectPtr<UPhysicsConstraintComponent> LiftConstraint;
	UPROPERTY(VisibleAnywhere, Category="Chaos") TObjectPtr<UPhysicsConstraintComponent> ReachConstraint;
	UPROPERTY(VisibleAnywhere, Category="Chaos") TObjectPtr<UPhysicsConstraintComponent> SideShiftConstraint;
	/** Fixed physical joints which make the two actual fork contact shapes part of the Chaos chain. */
	UPROPERTY(VisibleAnywhere, Category="Chaos") TObjectPtr<UPhysicsConstraintComponent> LeftForkFixedConstraint;
	UPROPERTY(VisibleAnywhere, Category="Chaos") TObjectPtr<UPhysicsConstraintComponent> RightForkFixedConstraint;

	UPROPERTY(VisibleAnywhere, Category="Kinematics") TObjectPtr<USceneComponent> MastAssembly;
	UPROPERTY(VisibleAnywhere, Category="Kinematics") TObjectPtr<USceneComponent> LiftCarriage;
	UPROPERTY(VisibleAnywhere, Category="Kinematics") TObjectPtr<USceneComponent> ReachCarriage;
	UPROPERTY(VisibleAnywhere, Category="Kinematics") TObjectPtr<USceneComponent> ForkCarriage;

	/** Rear three-quarter camera. It follows the entire pawn, including its lift/fork kinematics. */
	UPROPERTY(VisibleAnywhere, Category="Forklift camera") TObjectPtr<USpringArmComponent> CameraBoom;
	UPROPERTY(VisibleAnywhere, Category="Forklift camera") TObjectPtr<UCameraComponent> FollowCamera;
	UPROPERTY(EditAnywhere, Category="Forklift camera") float CameraMinPitchDeg = -65.f;
	UPROPERTY(EditAnywhere, Category="Forklift camera") float CameraMaxPitchDeg = -10.f;
	UPROPERTY(EditAnywhere, Category="Forklift camera") float CameraMinDistanceCm = 350.f;
	UPROPERTY(EditAnywhere, Category="Forklift camera") float CameraMaxDistanceCm = 1000.f;
	UPROPERTY(EditAnywhere, Category="Forklift camera") float CameraZoomStepCm = 75.f;

	/** One carriage-mounted insertion sensor. It follows lift, reach and side shift, never the user camera. */
	UPROPERTY(VisibleAnywhere, Category="Pallet sensor") TObjectPtr<USceneCaptureComponent2D> PalletSensorCapture;

	UPROPERTY(VisibleAnywhere, Category="Pallet sensor") TObjectPtr<UTextureRenderTarget2D> PalletSensorRenderTarget;
	/** Same carriage pose/projection as RGB. SCS_SceneDepth writes optical-axis scene depth to float R. */
	UPROPERTY(VisibleAnywhere, Category="Pallet sensor|RGB-D") TObjectPtr<USceneCaptureComponent2D> PalletSensorDepthCapture;
	UPROPERTY(VisibleAnywhere, Category="Pallet sensor|RGB-D") TObjectPtr<UTextureRenderTarget2D> PalletSensorDepthRenderTarget;
	/** Sensor transport validity.  This is deliberately wider than both the
	 * pickup working range and HUD display ranges; raw SceneDepth is retained. */
	UPROPERTY(EditAnywhere, Category="Pallet sensor|RGB-D") float DepthSensorMinimumCm = 1.f;
	UPROPERTY(EditAnywhere, Category="Pallet sensor|RGB-D") float DepthSensorMaximumCm = 100000.f;
	/** Automatic pickup's trusted working interval, not a render-target clamp. */
	UPROPERTY(EditAnywhere, Category="Pallet sensor|RGB-D") float DepthMinimumCm = 10.f;
	UPROPERTY(EditAnywhere, Category="Pallet sensor|RGB-D") float DepthMaximumCm = 1200.f;
	/** Fixed HUD ranges: U cycles close/wide and grey/false-colour views. */
	UPROPERTY(EditAnywhere, Category="Pallet sensor|Depth display") float DepthCloseDisplayMinimumCm = 10.f;
	UPROPERTY(EditAnywhere, Category="Pallet sensor|Depth display") float DepthCloseDisplayMaximumCm = 400.f;
	UPROPERTY(EditAnywhere, Category="Pallet sensor|Depth display") float DepthWideDisplayMinimumCm = 10.f;
	UPROPERTY(EditAnywhere, Category="Pallet sensor|Depth display") float DepthWideDisplayMaximumCm = 3000.f;
	/** A manual exposure is used for a deterministic machine sensor.  It can be
	 * disabled temporarily to compare with the scene's automatic exposure. */
	UPROPERTY(EditAnywhere, Category="Pallet sensor|RGB") bool bPalletSensorUseManualExposure = true;
	UPROPERTY(EditAnywhere, Category="Pallet sensor|RGB", meta=(EditCondition="bPalletSensorUseManualExposure")) float PalletSensorExposureBias = 1.f;
	/** Bounded histogram adaptation is an opt-in comparison mode (key 4).  The
	 * project uses extended luminance range, so these values are EV100 bounds. */
	UPROPERTY(EditAnywhere, Category="Pallet sensor|RGB") float PalletSensorAutoExposureMinEV100 = -2.f;
	UPROPERTY(EditAnywhere, Category="Pallet sensor|RGB") float PalletSensorAutoExposureMaxEV100 = 12.f;
	UPROPERTY(EditAnywhere, Category="Pallet sensor|RGB") float PalletSensorAutoExposureSpeedUp = 1.f;
	UPROPERTY(EditAnywhere, Category="Pallet sensor|RGB") float PalletSensorAutoExposureSpeedDown = .6f;
	/** Factory-only lighting calibration.  Applied as an absolute
	 * intensity at runtime so multiple forklift instances cannot dim lights more
	 * than once.  The map geometry and light placement stay unchanged. */
	UPROPERTY(EditAnywhere, Category="Factory lighting") bool bApplyFactoryRectLightOneStopCalibration = true;
	UPROPERTY(EditAnywhere, Category="Factory lighting", meta=(EditCondition="bApplyFactoryRectLightOneStopCalibration")) float FactoryRectLightCalibratedIntensity = 2000.f;
	UPROPERTY(EditAnywhere, Category="Pallet sensor|RGB-D") float DepthRgbDisagreementCm = 90.f;
	/** Depth is supporting evidence: it splits RGB body/background regions and
	 * validates openings, never independently declares an opening. */
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|RGB-D") float VisionDepthBodyContinuityCm = 32.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|RGB-D") float VisionDepthOpeningContrastCm = 18.f;

	/** Drawing-verified offsets, converted from the backrest/fork coordinate system; not raw component XYZ. */
	UPROPERTY(EditAnywhere, Category="Pallet sensor|Drawing dimensions") float PalletSensorHeightAboveForkTopCm = 19.f;
	UPROPERTY(EditAnywhere, Category="Pallet sensor|Drawing dimensions") float PalletSensorLateralOffsetFromCenterCm = 6.3f;
	UPROPERTY(EditAnywhere, Category="Pallet sensor|Drawing dimensions") float PalletSensorForwardOfBackrestCm = 2.6f;
	/** Simulation assumptions: not specified by the product drawing. */
	UPROPERTY(EditAnywhere, Category="Pallet sensor|Simulation") FRotator PalletSensorRelativeRotation = FRotator(-10.f, 0.f, 0.f);
	UPROPERTY(EditAnywhere, Category="Pallet sensor|Simulation") float PalletSensorBackrestClearanceCm = 5.f;
	UPROPERTY(EditAnywhere, Category="Pallet sensor|Simulation", meta=(ClampMin="30.0", ClampMax="140.0")) float PalletSensorFieldOfViewDeg = 78.f;
	UPROPERTY(EditAnywhere, Category="Pallet sensor", meta=(ClampMin="64", ClampMax="1920")) int32 PalletSensorWidthPx = 960;
	UPROPERTY(EditAnywhere, Category="Pallet sensor", meta=(ClampMin="64", ClampMax="1080")) int32 PalletSensorHeightPx = 540;
	UPROPERTY(EditAnywhere, Category="Pallet sensor", meta=(ClampMin="0.01", ClampMax="1.0")) float PalletSensorCaptureIntervalSeconds = 1.f / 30.f;
	UPROPERTY(EditAnywhere, Category="Pallet sensor") bool bPalletSensorCaptureActive = true;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision") float VisionProcessIntervalSeconds = .20f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision") float VisionMaximumFrameAgeSeconds = .75f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision") float MinimumOpeningConfidence = .62f;

	/** Colour/structure search. No pallet hue or material name is assumed. */
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Segmentation") int32 VisionCoarseGridColumns = 16;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Segmentation") int32 VisionCoarseGridRows = 16;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Segmentation") float VisionCoarseColorDistance = .19f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Segmentation") float VisionCoarseBrightnessDistance = .42f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Segmentation") float VisionFineColorDistance = .16f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Segmentation") float VisionFineBrightnessDistance = .50f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Segmentation") int32 VisionFineSearchPaddingPx = 32;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Segmentation") int32 VisionMaximumSubdivisionDepth = 3;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Segmentation") int32 VisionMinimumSubdivisionCellPx = 12;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Segmentation") int32 VisionMaximumFineCells = 1024;
	/** Bound expensive original-pixel refinement.  A locked tracking ROI is always
	 * processed first; global proposals are retained as a low-rate fallback. */
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Segmentation", meta=(ClampMin="1", ClampMax="32")) int32 VisionMaximumFineRegions = 10;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Segmentation") float VisionOpeningMinimumContrast = .12f;
	/** Known test-pallet opening geometry. Used only to convert pixel spacing to range; never reads an Actor position. */
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Known pallet") float VisionKnownOpeningCenterSpacingCm = 55.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Known pallet") float VisionKnownOpeningWidthCm = 45.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Known pallet") float VisionKnownOpeningHeightCm = 14.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoInsertSpeedScale = .20f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoApproachSpeedScale = .12f;
	/** Physical chassis motion used by the verified pickup path.  R/F is held at
	 * its starting position; the truck advances the real fork collision shapes. */
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion", meta=(ClampMin="0.1", ClampMax="5.0")) float AutoApproachMaximumSpeedCmPerSec = 5.f;
	/** Fraction of the normal forward drive command used only after final fork alignment. */
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion", meta=(ClampMin="0.1", ClampMax="0.85")) float AutoInsertDriveFraction = .20f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoApproachMaximumSteer = .35f;
	/** Closed-loop approach steering is intentionally conservative near centre. */
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoApproachLateralDeadbandCm = 2.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoApproachLateralHysteresisCm = 3.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoApproachLateralSteerGain = .025f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoApproachHeadingSteerGain = .40f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoApproachSteerRatePerSecond = .75f;
	/** Limits only RGB-D approach/alignment; manual steering keeps its own model. */
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion", meta=(ClampMin="0.1")) float AutoPrecisionYawRateDegPerSec = 6.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion", meta=(ClampMin="0.1")) float AutoPrecisionYawAccelerationDegPerSec2 = 12.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoApproachTargetDistanceCm = 150.f;
	/** Desired remaining distance from the fork tips to the detected pallet front.
	 * This is distinct from camera-to-pallet distance. */
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoApproachForkTipClearanceCm = 14.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoChassisApproachToleranceCm = 3.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoForkOpeningSideClearanceCm = 2.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoForkOpeningBottomClearanceCm = 1.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoDirectionToleranceDeg = 3.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoApproachLateralToleranceCm = 6.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoApproachTimeoutSeconds = 10.f;

	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoLiftSpeedScale = .25f;
	/** Requested physical depth after the fork tips cross the pallet front.
	 * Runtime control also keeps all but 10cm of the real tine length inside. */
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoRequiredInsertionCm = 105.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoMaximumInsertionCm = 115.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoMaximumApproachTravelCm = 260.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoTestLiftCm = 15.f;
	/** Pixel target is a calibrated simulation setting for the carriage camera, not an object-coordinate lookup. */
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision") float AutoTargetOpeningCenterYRatio = .58f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Motion") float AutoVerticalToleranceCm = 1.5f;
	/** One fixed rear-body LiDAR/IMU module. It is intentionally independent of the moving fork camera. */
	UPROPERTY(VisibleAnywhere, Category="LiDAR") TObjectPtr<UForkliftNavigationSensorComponent> NavigationSensor;
	UPROPERTY(VisibleAnywhere, Category="LiDAR") TObjectPtr<UStaticMeshComponent> NavigationSensorVisual;
    UPROPERTY(VisibleAnywhere, Category="LiDAR") TObjectPtr<UStaticMeshComponent> LidarPole7mRebuilt;

	/** Reapplies sizes after editing Dimensions in the Details panel (safe during construction). */
	virtual void OnConstruction(const FTransform& Transform) override;
	virtual void BeginPlay() override;
    virtual void PostLoad() override;
	UTextureRenderTarget2D* GetPalletSensorRenderTarget() const { return PalletSensorRenderTarget; }
	float GetSupportedLoadKg() const { return SupportedLoadKg; }
	bool IsOverRatedCapacity() const { return bOverRatedCapacity; }
	float GetCurrentStabilityMarginCm() const { return CurrentStabilityMarginCm; }
	bool IsStabilityLimitActive() const { return bStabilityLimitActive; }
	float GetCurrentDriveSpeedMultiplier() const { return CurrentDriveSpeedMultiplier; }
	float GetActiveLoadFriction() const { return ActiveLoadFriction; }
	float GetTargetForwardSpeedCmPerSec() const { return TargetForwardSpeedCmPerSec; }
	float GetCurrentForwardSpeedCmPerSec() const { return CurrentForwardSpeedCmPerSec; }
	FString GetActiveLoadCollisionStatus() const { return ActiveLoadCollisionStatus; }

	UTextureRenderTarget2D* GetPalletSensorDepthRenderTarget() const { return PalletSensorDepthRenderTarget; }
	const TArray<float>& GetLatestDepthCm() const { return LatestDepthCm; }
	bool IsDepthFrameValid() const { return bDepthFrameValid; }
	int32 GetDepthFrameId() const { return DepthFrameId; }
	int32 GetSensorFrameId() const { return SensorFrameId; }
	float GetDepthFrameTimestampSeconds() const { return DepthFrameTimestampSeconds; }
	const FString& GetLastDepthReadStatus() const { return LastDepthReadStatus; }
	int32 GetDepthDebugViewMode() const { return DepthDebugViewMode; }
	float GetDepthMinimumCm() const { return DepthMinimumCm; }
	float GetDepthMaximumCm() const { return DepthMaximumCm; }
	float GetDepthSensorMinimumCm() const { return DepthSensorMinimumCm; }
	float GetDepthSensorMaximumCm() const { return DepthSensorMaximumCm; }
	void GetDepthDisplayRange(float& OutMinimumCm, float& OutMaximumCm) const
	{
		const bool bWide = DepthDebugViewMode >= 2;
		OutMinimumCm = bWide ? DepthWideDisplayMinimumCm : DepthCloseDisplayMinimumCm;
		OutMaximumCm = bWide ? DepthWideDisplayMaximumCm : DepthCloseDisplayMaximumCm;
	}
	int32 GetDepthInvalidPixelCount() const { return DepthInvalidPixelCount; }
	int32 GetDepthBelowRangePixelCount() const { return DepthBelowRangePixelCount; }
	int32 GetDepthAboveRangePixelCount() const { return DepthAboveRangePixelCount; }
	int32 GetPalletSensorDisplayMode() const;
	bool IsDetailedSensorDiagnostics() const { return bDetailedSensorDiagnostics; }
	bool IsStatusHudVisible() const;
	const FString& GetLastRgbReadStatistics() const { return LastRgbReadStatistics; }
	FString GetLastRgbCaptureSettings() const;
	const FString& GetRgbExposureDiagnosticStatus() const { return RgbExposureDiagnosticStatus; }
	bool IsRgbExposureSweepActive() const { return bRgbExposureSweepActive; }
	bool IsUsingLegacyRgbCaptureProfile() const { return bUseLegacyRgbCaptureProfile; }
	const TArray<FColor>& GetLatestRgbCpuPixels() const { return LatestRgbCpuPixels; }

	const FOpeningDetection& GetOpeningDetection() const { return OpeningDetection; }
	/** Last control-eligible observation.  Never confuse it with the current frame. */
	const FOpeningDetection& GetLastTrackedOpeningDetection() const { return LastTrackedOpeningDetection; }
	const TArray<FVisionCandidateDebug>& GetVisionCandidates() const { return VisionCandidates; }
	const TArray<FString>& GetVisionPairDiagnostics() const { return VisionPairDiagnostics; }
	const TArray<uint8>& GetVisionMask() const { return VisionMask; }

	const TArray<uint8>& GetVisionRegionMask() const { return VisionRegionMask; }
	const TArray<uint8>& GetVisionRgbBodyMask() const { return VisionRgbBodyMask; }
	const TArray<uint8>& GetVisionHsvBodyMask() const { return VisionHsvBodyMask; }
	const TArray<uint8>& GetVisionQuadTreeBodyMask() const { return VisionQuadTreeBodyMask; }
	const TArray<uint8>& GetVisionBodyMask() const { return VisionBodyMask; }
	const TArray<int32>& GetVisionCoarseLabels() const { return VisionCoarseLabels; }
	const TArray<FIntRect>& GetVisionSubdivisionCells() const { return VisionSubdivisionCells; }
	const TArray<int32>& GetVisionSubdivisionDepths() const { return VisionSubdivisionDepths; }
	const TArray<FString>& GetVisionSubdivisionDiagnostics() const { return VisionSubdivisionDiagnostics; }
	int32 GetVisionMaskWidth() const { return VisionMaskWidth; }
	int32 GetVisionMaskHeight() const { return VisionMaskHeight; }
	int32 GetVisionCoarseGridColumns() const { return VisionCoarseColumns; }
	int32 GetVisionCoarseGridRows() const { return VisionCoarseRows; }
	const FIntRect& GetVisionBodyBounds() const { return VisionBodyBounds; }
	const FString& GetVisionFailureReason() const { return LastVisionFailureReason; }

	int32 GetVisionDebugViewMode() const { return VisionDebugViewMode; }
	FString GetVisionDebugViewName() const;
	const FString& GetVisionDebugViewStatus() const { return LastVisionDebugViewStatus; }
	EAutoPickupState GetAutoPickupState() const { return AutoPickupState; }
	const FString& GetAutoPickupStatus() const { return AutoPickupStatus; }
	void GetAutoPickupDiagnosticLines(TArray<FString>& OutLines) const;
	void NotifyAutoPickupButtonClick(bool bInsideButton, const FVector2D& ScreenPosition);

	void ToggleAutoPickup();
	bool StartNavigationToSelectedPallet(AActor* Pallet, bool bMonitorAssigned = false);
	bool GetPickupPrepositionLift(AActor* Pallet, float& OutLift) const;

		bool IsNavigationActive() const { return bNavigationActive || RackDropPhase != ERackDropPhase::Idle; }
	static FBox2D NavigationButtonRect(float Height) { return FBox2D(FVector2D(24.f,Height-154.f),FVector2D(264.f,Height-112.f)); }
	static FBox2D SlamMapRect(float Height) { const float Size=FMath::Min(300.f,Height*.40f); return FBox2D(FVector2D(20.f,100.f),FVector2D(20.f+Size,100.f+Size)); }
	bool SetNavigationGoalFromMapScreen(FVector2D ScreenPosition, float ViewportHeight);
	static FBox2D WorkStationButtonRect(float Height, int32 Index)
	{
		const float X = 274.f + 80.f * (Index % 3);
		const float Y = Height - 200.f + 46.f * (Index / 3);
		return FBox2D(FVector2D(X, Y), FVector2D(X + 76.f, Y + 42.f));
	}
	static constexpr int32 WorkStationCount = 6;
	static FString WorkStationLabel(int32 Index) { return FString::Printf(TEXT("%c구역"), TCHAR('A' + Index)); }
	static constexpr int32 RackBayCount = 12;
	static constexpr int32 RackSlotCount = 3 * RackBayCount;
	int32 RackMenuZone = INDEX_NONE;
	int32 RackMenuSlot = INDEX_NONE;
	static FBox2D RackMenuButtonRect(float Width, float Height, int32 Slot);
	void GoToStation(int32 Index, int32 Slot = INDEX_NONE, bool bResumingPendingRequest = false);
	bool GoToFleetPickupPoint(const FVector& WorldPoint);
	bool IsSupportedPallet(const AActor* Actor) const;
	bool HasPendingWorkStation() const { return PendingWorkStation != INDEX_NONE; }
	int32 GetSelectedWorkStation() const { return HasPendingWorkStation() ? PendingWorkStation : ActiveWorkStation; }
	bool IsWorkStationRegistered(int32 Index) const;
	FVector2D GetWorkStationPosition(int32 Index) const { return WorkStations[Index].Position; }
	bool GetWorkStationSlotDeck(int32 Index, int32 Slot, FBox& OutDeck) const;
	bool HasSupportedPallet() const { return bIsLoaded || CarriedPallet != nullptr || !SupportedLoadActors.IsEmpty(); }
	bool IsRackHeightAlignmentActive() const { return RackHeightTarget.IsSet(); }
	void ToggleNavigation();
	void StopNavigation();
	/** Fleet controls: set by the manager when this vehicle joins the fleet. */
	void SetFleetIdentity(int32 InFleetId, AForkliftFleetManager* InManager);
	void SetFleetOperationMessage(const FString& Message) { FleetOperationStatus = Message; }
	void SetFleetProtectedRegion(const FBox& Region, bool bEnabled);
	int32 GetFleetId() const { return FleetId; }
	void SetFleetTaskRank(const FString& JobId, int32 Priority, double Created, int64 EnqueueOrder);
	void ClearFleetTaskRank(const FString& JobId);
	bool HasFleetTaskRank() const { return !FleetTaskRankJobId.IsEmpty(); }
	int32 GetFleetTaskPriority() const { return FleetTaskPriority; }
	double GetFleetTaskCreated() const { return FleetTaskCreated; }
	int64 GetFleetTaskEnqueueOrder() const { return FleetTaskEnqueueOrder; }
	bool IsEmergencyStopActive() const { return bManualEmergencyStopActive; }
	const FString& GetSafetyInterlockStatus() const { return SafetyInterlockStatus; }
	const FString& GetFleetOperationStatus() const { return FleetOperationStatus; }
	int32 GetDeployedFleetSize() const;
	bool TryFleetDeadlockYield(const FString& Reason);
	bool IsFleetPickupActive() const { return IsAutoPickupMotionActive(); }
	void ToggleFleetOperation();
	void StopFleetWork();
	const FString& GetNavigationStatus() const { return NavigationStatus; }
	void GetNavigationDiagnosticLines(TArray<FString>& OutLines) const;
	const TArray<FVector2D>& GetNavigationRoute() const { return NavigationRoute; }
	bool HasNavigationGoal() const { return bNavigationGoalSet; }
	FVector2D GetNavigationGoal() const { return NavigationGoal; }
	bool IsNavigationPickupWaypoint() const { return bNavigationPickupTask && bNavigationPickupPrestage; }
	FVector2D GetNavigationMapPose() const;
	float GetNavigationMapHeading() const;

	static FString AutoPickupStateToString(EAutoPickupState State);

private:
	friend class UForkliftTransportComponent;
	void BeginNavigationRecovery(const FString& Reason);
	float NavigationRecoveryStart = -1.f;
	int32 NavigationRecoveryScan = 0, NavigationRecoveryAttempts = 0, NavigationEscapeAttempts = 0;
	FString NavigationRecoveryReason;
	TMap<FIntPoint, double> NavigationAvoidUntil;
		void UpdateNavigation(float Dt);
	void UpdateWorkStationSign(int32 Index, const FVector& Position, const FRotator& Heading);
	float NextWorkStationSearch = 0.f;
	bool bRackRowsScanned = false;
	FBox RackRows[WorkStationCount];
	TOptional<FBox> RackBayDecks[WorkStationCount][RackBayCount];
	int32 PendingRackSlot = INDEX_NONE;
	int32 ActiveRackSlot = INDEX_NONE;
	TOptional<FBox> RackUpperDecks[WorkStationCount][RackBayCount][2];
	UPROPERTY(EditAnywhere, Category="Navigation|Simulation") bool bAllowSimulatorPoseFallback = true;
	UPROPERTY(EditAnywhere, Category="Camera|Mount") bool bCameraPanTiltMount = true;
	UPROPERTY(EditAnywhere, Category="Camera|Mount", meta=(ClampMin="1.0", ClampMax="90.0")) float CameraMountTurnSpeedDegPerSec = 30.f;
	TOptional<FBox> RackHeightTarget;
	float RackHeightStarted = 0.f;
	float RackHeightCommand = 0.f;
	float RackMeasuredLift = 0.f;
	int32 RackHeightFrame = 0;
	int32 RackHeightStableFrames = 0;
	void UpdateRackHeight(float Dt);
	enum class ERackDropPhase : uint8 { Idle, Lift, Insert, Lower, Withdraw, Stow };
	ERackDropPhase RackDropPhase = ERackDropPhase::Idle;
	TWeakObjectPtr<AActor> RackDropLoad;
	FBox RackDropDeck{ForceInit};
	float RackDropDeadline = 0.f;
	float RackDropReleaseLift = 0.f;
	float RackDropSettleSince = -1.f;
	FVector RackDropStart = FVector::ZeroVector;
	void BeginRackDrop(const FBox& Deck);
	void UpdateRackDrop(float Dt);
	int32 PendingWorkStation = INDEX_NONE;
	bool SetNavigationGoalInMap(FVector2D Goal, int32 StationIndex = INDEX_NONE);
	struct FWorkStation
	{
		FVector2D Position = FVector2D::ZeroVector;
		FVector WorldPosition = FVector::ZeroVector;
		float Heading = 0.f;
		int32 MapGeneration = -1;
	};
	FWorkStation WorkStations[WorkStationCount];
	FWorkStation RackApproach;
	TWeakObjectPtr<class UTextRenderComponent> WorkStationSigns[WorkStationCount];
	int32 ActiveWorkStation = INDEX_NONE;
		bool PlanNavigationRoute(FVector2D Start);
	bool SelectExplorationGoal(FVector2D Start);
	bool HasFactoryRackRows() const;
	float GetNavigationHeading(const UForkliftSlamComponent& Slam) const;
	bool bUsingFactoryOdometry = false;
	int32 FactoryPoseGeneration = INDEX_NONE;
	float FactoryMapToWorldYaw = 0.f;
	FVector2D FactoryMapOriginInWorld = FVector2D::ZeroVector;
	void ScanRackRows();
	void GoToServicePoint(const FVector& WorldGoal, bool bUnload = false);
    bool bServiceUnload = false;
	TOptional<FVector> FactoryServiceGoal;
	TOptional<float> FactoryServiceHeading;
	struct FDockingPoint { FVector Position; float Yaw; float Direction; bool bFinal; };
	TArray<FDockingPoint> DockingRoute;
	int32 DockingRouteIndex = 0;
    bool bDockingModeActive = false;
	FVector DockingProgressPosition = FVector::ZeroVector;
	float DockingProgressTime = 0.f;
	bool IsDockingPoseClear(const FVector& Position, float YawDegrees) const;
	bool PlanDockingRoute();
	void UpdateDockingRoute(float Dt);
	void ResolveWorkStations(const class UForkliftSlamComponent& Slam, const FVector2D& Start);
	bool IsFactoryAisleClear(const FVector& Position, float Radius) const;
	TArray<FVector2D> ExplorationVisited;
	TMap<FIntPoint,double> ExplorationBlockedUntil;
	int32 ExplorationBlockedGoals = 0;
	float NavigationTrackingWaitStart = -1.f;
	bool bNavigationActive = false, bNavigationGoalSet = false, bNavigationGoalIsManual = false;
	TWeakObjectPtr<AActor> NavigationPickupTarget;
	TWeakObjectPtr<AActor> MonitorPickupTarget;
	bool bNavigationPickupTask = false;
	bool bNavigationPickupPrestage = false;
	bool bNavigationPickupTurnStage = false;
	FVector2D NavigationPickupPrestageGoal = FVector2D::ZeroVector;
	FVector2D NavigationPickupFinalGoal = FVector2D::ZeroVector;
	bool bRackApproachPrestage = false;
	bool bRackApproachCenterlineStage = false;
	bool bRackAlignmentBacking = false;
	FVector2D RackApproachFinalGoal = FVector2D::ZeroVector;
	bool bNavigationPickupLowering = false;
	float NavigationPickupLiftCommand = 0.f, NavigationPickupLowerProgressLift = 0.f, NavigationPickupLowerProgressTime = 0.f;
	FVector NavigationPickupTargetStart = FVector::ZeroVector;
	FQuat NavigationPickupTargetStartRotation = FQuat::Identity;
	float NavigationPickupHeadingWorldRad = 0.f;
	float NavigationPickupDiagnosticTime = -BIG_NUMBER;
	bool bFleetPickupGoal = false;
	float FleetPickupHeadingWorldRadians = 0.f;
	int32 NavigationMapGeneration = -1;
	FVector2D NavigationGoal = FVector2D::ZeroVector, NavigationProgressPosition = FVector2D::ZeroVector;
	TArray<FVector2D> NavigationRoute;
	float NavigationReplanTime = 0.f, NavigationProgressTime = 0.f;
	FString NavigationStatus = TEXT("하단 랜덤 순찰 시작 버튼을 누르세요");
	UPROPERTY(VisibleAnywhere, Category="Fleet") int32 FleetId = INDEX_NONE;
	FString FleetTaskRankJobId;
	int32 FleetTaskPriority = 0;
	double FleetTaskCreated = 0.0;
	int64 FleetTaskEnqueueOrder = 0;
	UPROPERTY(VisibleAnywhere, Category="Fleet") FString FleetOperationStatus = TEXT("대기");
	FBox FleetProtectedRegion{ForceInit};
	bool bFleetProtectedRegionActive = false;
	TWeakObjectPtr<AForkliftFleetManager> FleetManager;
	float DriveInput = 0.f, SteerInput = 0.f, LiftInput = 0.f, ReachInput = 0.f, SideShiftInput = 0.f;
	/** Automatic commands deliberately use a separate channel. Axis bindings invoke
	 * their callbacks with zero every frame, so sharing DriveInput would erase a
	 * valid automatic command before the chassis Tick consumes it. */
	float AutoDriveInput = 0.f, AutoSteerInput = 0.f, AutoLiftInput = 0.f, AutoReachInput = 0.f, AutoSideShiftInput = 0.f;
	bool bPickupPrepositionLift = false;
	float PickupPrepositionLiftTarget = 0.f, PickupPrepositionLastLift = 0.f, PickupPrepositionLastProgressTime = 0.f;
	float LastAppliedDriveInput = 0.f, LastAppliedSteerInput = 0.f, LastAppliedLiftInput = 0.f, LastAppliedReachInput = 0.f, LastAppliedSideShiftInput = 0.f;
	float LiftCm = 0.f, ReachCm = 0.f, SideShiftCm = 0.f;
	float TargetForwardSpeedCmPerSec = 0.f, CurrentForwardSpeedCmPerSec = 0.f, CurrentYawRateDegPerSec = 0.f, DriveDebugElapsed = 0.f;
	enum class ETransportPhase : uint8 { None, PickupWithdraw, Raise, Lower, Settle, Retract, BackOut };
	ETransportPhase TransportPhase = ETransportPhase::None;
	bool bTransportHeightAdjusted = false;
	bool bTransportPickupContactPending = false;
	float TransportPickupRetryAt = 0.f;
	float TransportPhaseElapsed = 0.f;
	TWeakObjectPtr<AActor> TransportUnloadTarget;
	bool bTransportUnloadGroundVerified = false;
	bool bTransportUnloadWithdrawalComplete = false;
	float TransportSupportLossSeconds = 0.f;
	FVector TransportBackOutStart = FVector::ZeroVector;
	float TransportBackOutTargetCm = 200.f;
	bool bNavigationEscapeBackOut = false;
	bool TryNavigationBackOut(const FString& Reason);
	int32 TransportStation = INDEX_NONE;
	void UpdateTransportAutomation(float Dt);
	void BeginTransportUnload(int32 StationIndex);
	bool IsSupportedLoadFullyInserted() const;
	bool IsGroundPalletReadyForLift() const;
	float SupportedLoadKg = 0.f, CurrentDriveSpeedMultiplier = 1.f, ActiveLoadFriction = 0.f;
	FVector RolloverPivotWorld = FVector::ZeroVector, RolloverAxisWorld = FVector::RightVector;
	FVector RolloverCenterOfMassLocal = FVector::ZeroVector;
	FVector RolloverInitiatingAccelerationWorld = FVector::ZeroVector;
	FVector RolloverInertialAccelerationWorld = FVector::ZeroVector;
	FVector RolloverStartLocation = FVector::ZeroVector;
	FQuat RolloverStartRotation = FQuat::Identity;
	float RolloverTotalMassKg = 0.f, RolloverAngularVelocityRadPerSec = 0.f;
	float RolloverVerticalOffsetCm = 0.f;
	int32 RolloverSupportEdgeIndex = INDEX_NONE;
	float LastSupportedLoadSlipLogTime = -BIG_NUMBER;
	float CollisionSafetyStopRemainingSeconds = 0.f;
	float SafetyClearPathHoldRemainingSeconds = 0.f;
	FString LastLoggedSafetyInterlockStatus;
	UPROPERTY(Transient) TObjectPtr<AFactoryTrafficTestCart> TrafficTestCart;
	float CollisionMeasureDeltaSeconds = 1.f / 60.f;
	int32 LastImpactResponseFrameNumber = INDEX_NONE;
	int32 LastLoadEjectFrameNumber = INDEX_NONE;
	TArray<TWeakObjectPtr<AActor>> SupportedLoadActors;
	FString ActiveLoadCollisionStatus = TEXT("No supported load");
	float CameraPitchDeg = -24.f, CameraYawDeg = -35.f, CameraDistanceCm = 700.f;
	float PalletSensorCaptureElapsed = 0.f;

	int32 SensorFrameId = 0, DepthFrameId = -1;
	/** IDs and transforms stamped when the paired capture requests are issued,
	 * never at asynchronous CPU readback completion. */
	int32 RgbCaptureId = -1, DepthCaptureId = -1;
	float DepthFrameTimestampSeconds = -BIG_NUMBER;
	FTransform RgbFrameCameraTransform, DepthFrameCameraTransform;
	float LastRgbDepthCapturePositionDeltaCm = -BIG_NUMBER;
	float LastRgbDepthCaptureRotationDeltaDeg = -BIG_NUMBER;
	TArray<float> LatestDepthCm;
	/** Exact FColor values passed to the detector after CPU readback.  HUD uses
	 * this only in O mode 5 to compare CPU data against the render target. */
	TArray<FColor> LatestRgbCpuPixels;
	FString LastRgbCaptureSettings = TEXT("RGB capture settings: not measured");
	FString RgbExposureDiagnosticStatus = TEXT("1: lighting/camera audit | 2: exposure capture | 3: capture profile=current");
	bool bRgbExposureSweepActive = false;
	/** Diagnostic-only compatibility mode that reproduces the committed
	 * pre-merge SceneCapture exposure path without reverting LiDAR/navigation. */
	bool bUseLegacyRgbCaptureProfile = false;
	bool bRgbExposureSweepPreviousManual = true;
	float RgbExposureSweepPreviousBias = 0.f;
	int32 RgbExposureSweepStage = 0;
	int32 RgbExposureSweepPendingCaptureId = -1;
	/** One same-cycle evidence frame using the current exposure mode.  Unlike an
	 * EV sweep it does not replace Histogram auto exposure with Manual. */
	int32 RgbReferenceCapturePendingId = -1;
	FString RgbReferenceCaptureLabel;
	/** The sweep must not read a render target until the capture commands queued
	 * for its stamped cycle have completed. */
	FRenderCommandFence RgbExposureSweepCaptureFence;
	bool bDepthFrameValid = false;
	int32 DepthValidPixelCount = 0;
	int32 DepthInvalidPixelCount = 0, DepthBelowRangePixelCount = 0, DepthAboveRangePixelCount = 0;
	float DepthObservedMinimumCm = -BIG_NUMBER, DepthObservedMaximumCm = -BIG_NUMBER, LastDepthReadTime = -BIG_NUMBER;
	FString LastDepthReadStatus = TEXT("not measured");
	float VisionProcessElapsed = 0.f, AutoPickupStateElapsed = 0.f, AutoLiftStartCm = 0.f, AutoLiftPalletStartZ = 0.f, AutoRequiredForwardTravelCm = -BIG_NUMBER, AutoMaximumForwardTravelCm = -BIG_NUMBER;
	TWeakObjectPtr<AActor> AutoPickupSelectedPallet;
	bool bDetectionBackoutActive = false, bDetectionBackoutAttempted = false;
	bool bDetectionBackoutReacquiringLockedTarget = false;
	int32 AutoPickupRecoveryBackoutAttempts = 0;
	int32 InitialOpeningSearchBackouts = 0;
	float InitialSearchYawStartDeg = 0.f, InitialSearchYawOffsetDeg = 0.f;
	FVector DetectionBackoutStart = FVector::ZeroVector, DetectionBackoutForward = FVector::ForwardVector;
	float DetectionBackoutTargetCm = 20.f;
	FVector DetectionSearchOrigin = FVector::ZeroVector, DetectionSearchTargetAnchor = FVector::ZeroVector;
	float DetectionSearchMaxRadiusCm = 1800.f;
	bool bDetectionSearchOriginValid = false, bDetectionSearchForward = false;
	void BeginDetectionSearchMovement(int32 Retry);
	FVector AutoInsertionStartLocation = FVector::ZeroVector;
	FVector AutoInsertionStartForward = FVector::ForwardVector;
	FVector AutoInsertionTargetStartLocation = FVector::ZeroVector;
	FQuat AutoInsertionTargetStartRotation = FQuat::Identity;
	bool bAutoInsertionPlanEntryConfirmed = false;
	FVector AutoInsertionOpeningWorld[2] = {FVector::ZeroVector, FVector::ZeroVector};
	FVector AutoInsertionOpeningUp = FVector::UpVector;
	float AutoInsertionOpeningHeight[2] = {0.f, 0.f};
	float AutoInsertionOpeningWidth[2] = {0.f, 0.f};
	float AutoInsertionStartLiftCm = 0.f, AutoInsertionStartSideShiftCm = 0.f;
	float AutoInsertionBaselineLateralCm = 0.f;
	bool bAutoInsertionOcclusionConfirmed = false;
	float AutoInsertionPlanTimeoutSeconds = 0.f;
	float AutoInsertionInitialGapCm = 0.f;
	float AutoInsertionLastObservedTravelCm = 0.f;
	float AutoInsertionLastObservedTime = -BIG_NUMBER;
	float AutoInsertionLastProgressTime = -BIG_NUMBER;
	float AutoInsertionProgressCm = 0.f;
	float AutoInsertionConflictStartTime = -BIG_NUMBER;
	float AutoInsertionHeightUnavailableStartTime = -BIG_NUMBER;
	int32 AutoInsertionHeightUnavailableAnalysisFrame = -1;
	int32 AutoInsertionConflictAnalysisFrame = -1;
	int32 AutoInsertionConflictFrames = 0;
	FVector AutoApproachStartLocation = FVector::ZeroVector, AutoApproachStartForward = FVector::ForwardVector;
	float AutoApproachStartDistanceCm = -BIG_NUMBER, AutoApproachRequiredTravelCm = -BIG_NUMBER, LastAutoApproachTravelCm = -BIG_NUMBER;
	float AutoApproachPlannedTravelCm = -BIG_NUMBER, AutoApproachTravelBudgetCm = -BIG_NUMBER;
	int32 AutoApproachReplanCount = 0;
	float AutoRequiredForkAdvanceCm = -BIG_NUMBER, AutoChassisAdvanceNeededCm = -BIG_NUMBER, AutoReachTargetCm = -BIG_NUMBER, AutoInsertionStartReachCm = -BIG_NUMBER;
	float LastAutoCameraDistanceCm = -BIG_NUMBER, LastAutoForkTipRemainingCm = -BIG_NUMBER;
	int32 LastApproachDistanceLogSensorFrameId = -1;
	float AutoApproachLastProgressDistanceCm = -BIG_NUMBER, AutoApproachLastProgressTime = -BIG_NUMBER;
	bool bLastAutoApproachBlocked = false;
	/** Last actual observation of the locked target; it is never presented as a
	 * new detection after a failed frame.  It only constrains the next search ROI. */
	FOpeningDetection LastTrackedOpeningDetection;
	float LastTrackedOpeningTime = -BIG_NUMBER;
	int32 LockedTargetMissFrames = 0;
	float FilteredApproachLateralCm = 0.f, PreviousApproachLateralCm = 0.f;
	float LastAutoApproachTravelForHeadingCm = 0.f, AutoApproachHeadingErrorRad = 0.f;
	float LastAutoYawDeltaDeg = 0.f;
	float AutoApproachAccumulatedYawDeg = 0.f;
	FVector LastTrackedActorLocation = FVector::ZeroVector;
	float LastTrackedOpeningSeparationPx = 0.f;
	/** A target is assigned only after stable, control-eligible RGB-D frames.
	 * World points are sensor measurements transformed at capture time; actor
	 * names/bounds are never used for pallet identity. */
	int32 LockedTargetId = 0;
	FVector LockedTargetFrontWorld = FVector::ZeroVector;
	FVector LockedTargetLeftWorld = FVector::ZeroVector;
	FVector LockedTargetRightWorld = FVector::ZeroVector;
	bool bLockedTargetWorldValid = false;
	bool bLastVisionPartialTargetEvidence = false;
	float TrackingRecoveryStartTime = -BIG_NUMBER;
	float TrackingRecoveryAccumulatedSeconds = 0.f;
	int32 TrackingRecoveryStableFrames = 0;
	int32 TrackingRecoveryLastAnalysisFrame = -1;
	uint16 TrackingRecoveryRecentObservations = 0;
	bool bResumeAlignmentAfterTracking = false;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Tracking") float TrackingRecoveryTimeoutSeconds = 4.f;
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Tracking") float TrackingRecoveryTotalTimeoutSeconds = 30.f;
	/** After a verified RGB-D lock, control can transform the locked target back
	 * into the moving ForkCarriage frame instead of requiring a full pair on
	 * every capture.  New RGB-D pairs still remain the only target update path. */
	UPROPERTY(EditAnywhere, Category="Auto pickup|Vision|Tracking", meta=(ClampMin="1.0", ClampMax="60.0")) float LockedTargetOdometryTimeoutSeconds = 40.f;
	bool bAutoApproachStraightDiagnostic = false;
	bool bApproachSteeringInDeadband = false;
	bool bSavedLastValidVisionArtifact = false, bSavedFirstVisionFailureArtifact = false;
	TArray<FColor> LastSuccessfulVisionPixels;
	int32 OpeningStableFrames = 0, AlignmentStableFrames = 0;
	int32 LastStableOpeningVisionFrame = -1, LastStableAlignmentVisionFrame = -1;
	int32 LastVisionCandidateCount = -1;
	TArray<FVisionCandidateDebug> VisionCandidates;
	TArray<FString> VisionPairDiagnostics;
	/** Fine-resolution masks are HUD diagnostics only; source pixels remain unchanged in the render target. */
	TArray<uint8> VisionMask, VisionRegionMask, VisionRgbBodyMask, VisionHsvBodyMask, VisionQuadTreeBodyMask, VisionBodyMask;
	TArray<int32> VisionCoarseLabels;
	TArray<FIntRect> VisionSubdivisionCells;
	TArray<int32> VisionSubdivisionDepths;
	TArray<FString> VisionSubdivisionDiagnostics;
	int32 VisionMaskWidth = 0, VisionMaskHeight = 0, LastVisionSearchStartY = -1;
	int32 VisionCoarseColumns = 0, VisionCoarseRows = 0;
	FIntRect VisionBodyBounds = FIntRect(0, 0, 0, 0);
	FString LastVisionFailureReason = TEXT("Not processed");
	FString LastVisionStageStatus = TEXT("not processed");
	int32 VisionDebugViewMode = 0;
	FString LastVisionDebugViewStatus = TEXT("O mode 0 RGB Render Target source; awaiting capture");
	int32 LastObservedVisionDebugViewMode = -1;
	bool bVisionDebugViewChangedByOInput = false;
	bool bSensorOcclusionDiagnosticHideForks = false;
	int32 LastVisionFrameNumber = 0, LastProcessedSensorFrameId = -1;
	int32 AutoPickupAttemptId = 0, LastVisionSuccessSensorFrameId = -1, FirstVisionFailureAfterSuccessSensorFrameId = -1;

	bool bLastVisionReadSucceeded = false;
	bool bLastVisionHadValidPair = false;
	FString LastRgbReadStatistics = TEXT("RGB CPU: not measured");
	float LastVisionProcessTime = -BIG_NUMBER;
	float LastButtonClickTime = -BIG_NUMBER;
	FString LastButtonInput = TEXT("미입력");
	FString LastPixelReadStatus = TEXT("미처리");
	float LastAlignmentLateralErrorCm = -BIG_NUMBER;
	float LastAlignmentLiftCorrectionCm = -BIG_NUMBER;

	float LastMeasuredOpeningBottomCm = -BIG_NUMBER, LastMeasuredOpeningTopCm = -BIG_NUMBER, LastAllowedForkTopMinCm = -BIG_NUMBER, LastAllowedForkTopMaxCm = -BIG_NUMBER, LastForkTopLocalCm = -BIG_NUMBER, LastHeightTargetLiftCm = -BIG_NUMBER;
	/** Last capture cycle for which height alignment was logged.  Control ticks
	 * can outnumber sensor frames, so this prevents repeated stale warnings. */
	int32 LastHeightDecisionSensorFrameId = -1;
	bool bPreApproachHeightAlignment = false;
	int32 InvalidHeightRangeVisionFrames = 0;
	float LastVisionTotalMs = 0.f, LastVisionMaxMs = 0.f;
	float LastVisionRgbReadMs = 0.f, LastVisionDepthReadMs = 0.f, LastVisionCoarseMs = 0.f, LastVisionFineMs = 0.f, LastVisionPairMs = 0.f;
	FString LastAutoFailureReason;
	int32 LastAutoFailureSensorFrameId = -1;
	float LastAutoFailureTime = -BIG_NUMBER;

	float LastAutoInsertionTravelCm = -BIG_NUMBER;
	bool bLastAutoDriveBlocked = false;
	bool bLastPhysicalPalletContact = false;
	float LastPhysicalPalletRiseCm = -BIG_NUMBER;
	FOpeningDetection OpeningDetection, LockedOpeningDetection;
	EAutoPickupState AutoPickupState = EAutoPickupState::Idle;
	FString AutoPickupStatus = TEXT("Idle");
	int32 PalletSensorDisplayMode = 0;

	int32 DepthDebugViewMode = 0;
	bool bDetailedSensorDiagnostics = false;
	bool bStatusHudVisible = false;

	bool bCameraOrbiting = false, bWasDriving = false;
	float LastCollisionLogTime = -BIG_NUMBER;
	float LastActuatorLogTime = -BIG_NUMBER;
	float LastInputLogTime = -BIG_NUMBER;
	float LastCollisionDebugHeartbeatTime = -BIG_NUMBER;
	float LastCollisionHitExpireTime = -BIG_NUMBER;
	/** Constraint-space centres. Linear limits are symmetric, so a one-sided user stroke is centred around these values. */
	float LiftConstraintCentreCm = 0.f;
	float ReachConstraintCentreCm = 0.f;
	float LiftNativeDriveTargetCm = 0.f;
	float ReachNativeDriveTargetCm = 0.f;
	float ReachRestRelativeXcm = 0.f;
	FString LastCollisionLogSignature;
	FString CollisionDebugStatus;
	FHitResult LastCollisionHit;
	TWeakObjectPtr<UPrimitiveComponent> LastBlockingComponent;
	void Drive(float Value); void Steer(float Value); void Lift(float Value); void Reach(float Value); void SideShift(float Value);
	void CameraYaw(float Value); void CameraPitch(float Value); void CameraZoom(float Value);
	void BeginCameraOrbit(); void EndCameraOrbit(); void ResetCamera();
	void ToggleCollisionDebug();
	void TogglePalletSensorDisplay();
	void TogglePalletSensorCapture();
	void ToggleVisionDebugView();

	void ToggleDepthDebugView();
	void StartRgbExposureSweep();
	void ToggleRgbCaptureProfile();
	void TogglePalletSensorExposureMode();
	void CaptureRgbExposureReference();
	void ToggleDetailedSensorDiagnostics();
	void ToggleStatusHud();
	void ToggleSelectionMapInput();
	void ToggleAutoApproachStraightDiagnostic();
	void ToggleSensorOcclusionDiagnostic();
	void ToggleLidarDebug();
	void LogSceneLightingAudit();
	void ApplyFactoryRectLightCalibration();
	void UpdatePalletSensorSettings();
	void ProcessOpeningVision();
	bool ReadSynchronizedDepthFrame();
	void UpdateDepthForOpeningDetection();
	bool TrySelectedPalletDepthDetection();
	void SaveVisionTransitionArtifacts(const TArray<FColor>& Pixels, bool bValidFrame);
	void SaveRgbExposureSweepArtifact(const TArray<FColor>& Pixels, float ExposureBias, int32 CaptureId, const FString& CaptureKind) const;

	void ToggleSlamMapDebug();
	void ToggleTrafficTestCart();
	void ToggleLegacyTrafficTestCart();
	void ToggleManualEmergencyStop();

	void UpdateAutoPickup(float DeltaSeconds);
	void SetAutoPickupState(EAutoPickupState NewState, const FString& Status);
	void CancelAutoPickup(const FString& Reason, bool bFailure);
	bool HasPhysicalPalletLift(float& OutPalletRiseCm) const;

	bool ComputeAutoInsertionGeometry(const FOpeningDetection& Detection, float& OutForkTipToFrontCm, float& OutRemainingForkAdvanceCm, float& OutReachRemainingCm, float& OutChassisAdvanceCm, float& OutLateralErrorCm, float& OutLiftCorrectionCm, bool* OutHeightTargetValid = nullptr) const;
	bool ComputeOpeningHeightAlignment(const FOpeningDetection& Detection, float& OutAllowedForkTopMinCm, float& OutAllowedForkTopMaxCm, float& OutCurrentForkTopLocalCm, float& OutTargetLiftStrokeCm) const;
	void UpdateLockedTargetWorldMeasurement(const FOpeningDetection& Detection);
	bool BuildLockedTargetOdometryPrediction(FOpeningDetection& OutPrediction) const;
	void ClearAutomaticCommands();
	bool IsAutoPickupMotionActive() const;
	float GetForkTipAheadOfSensorCm() const;

	void ConfigureKinematicForkMechanism();
	void ApplyKinematicForkControls(float DeltaSeconds);
	void UpdateSupportedLoadState();
	void GetSupportedPalletShapes(TArray<UBoxComponent*>& OutShapes) const;
	float GetNavigationHalfWidth() const;
	float ComputeStabilitySpeedMultiplier(float LongitudinalAccelerationCmPerSec2, float LateralAccelerationCmPerSec2);
	void ApplySupportedLoadInertialForces(const FVector& ChassisLinearAccelerationWorld, float YawRateRadPerSec, float YawAccelerationRadPerSec2);
	bool BeginChassisRolloverIfNeeded();
	void UpdateChassisRollover(float DeltaSeconds);
	void SetConstraintFramesAtPose(UPhysicsConstraintComponent* Constraint, UPrimitiveComponent* Body1, UPrimitiveComponent* Body2, const FTransform& JointWorld, const FVector& Frame2Offset);
	FVector GetConstraintFrameDelta(const UPhysicsConstraintComponent* Constraint, const UPrimitiveComponent* Body1, const UPrimitiveComponent* Body2) const;
	float GetForkTopHeightAboveGroundCm() const;
	void ConfigureLiftHeightReference();
	void UpdateMastVisuals(float ActualLiftCm);
	void LogInputInvocation(const TCHAR* InputName, float Value);
	float ApplyFactorySafetyInterlocks(float RequestedSpeedCmPerSec, float DeltaSeconds);
	void ApplyDimensions();
	void SpawnPallet();
	void InteractWithPallet();
	bool SweepForkliftPart(UBoxComponent* Component, const FVector& WorldDelta, const TCHAR* Operation, FHitResult& OutHit, const AActor* ExtraIgnoredActor = nullptr);
	bool SweepForkliftBody(const FVector& WorldDelta, const TCHAR* Operation, FHitResult& OutHit, bool bRecordCollision = true);
	bool SweepForkPartAgainstFixedObstacle(UBoxComponent* Component, const FVector& WorldDelta, const TCHAR* Operation, FHitResult& OutHit);
	bool IsForkAxisMotionBlockedByFixedObstacle(const FVector& WorldDelta, const TCHAR* Operation);
	bool WouldForkRotationHitFixedObstacle(float DeltaYawDegrees) const;
	bool SweepCarriedPallet(const FVector& WorldDelta, const TCHAR* Operation, FHitResult& OutHit);
	bool SweepLoadAgainstExternal(AActor* LoadActor, const TArray<TObjectPtr<UBoxComponent>>& LoadShapes, const FVector& WorldDelta, const TCHAR* Operation, FHitResult& OutHit);
	bool IsMovementDeeperIntoInitialOverlap(const FHitResult& Hit, const FVector& WorldDelta) const;
	void RecordCollision(const TCHAR* Operation, UPrimitiveComponent* SourceComponent, const FHitResult& Hit, const FVector& WorldDelta, bool bBlocked);
	void DrawCollisionDebug();
	void DrawPalletSensorDebug() const;
	void EmitDriveDiagnostic(const FVector& StartLocation, const FVector& EndLocation, const FHitResult& Hit);
	void LogInitialDriveOverlaps();
	UStaticMeshComponent* CreateVisual(const TCHAR* Name, USceneComponent* Parent);
	UPROPERTY() TObjectPtr<APallet> CarriedPallet;
	UPROPERTY(Transient) TObjectPtr<UPhysicalMaterial> ForkContactPhysicalMaterial;
	bool bPalletSupportedAutomatically = false;
	bool bCarriedPalletResting = false;
	FString PalletSupportDebugStatus;
	FString ActuatorDebugStatus;
	bool bChaosConfigured = false;
	bool bChaosInitialPoseLogged = false;
};
