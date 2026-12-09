#include "Forklift/AutomatedForklift.h"
#include "Forklift/ForkliftTransportComponent.h"
#include "Components/TextRenderComponent.h"
#include "Forklift/ForkliftNavigationSensorComponent.h"
#include "Forklift/ForkliftFleetManager.h"
#include "Forklift/ForkliftSlamComponent.h"
#include "Components/BoxComponent.h"
#include "Components/PrimitiveComponent.h"
#include "Engine/World.h"
#include "EngineUtils.h"
#include "Engine/StaticMeshActor.h"
#include "Forklift/Pallet.h"
#include "Forklift/WoodPallet.h"
#include "Forklift/ForkliftPlayerController.h"

namespace
{
	FVector2D NavRotate(FVector2D P, float A)
	{
		return FVector2D(FMath::Cos(A)*P.X-FMath::Sin(A)*P.Y, FMath::Sin(A)*P.X+FMath::Cos(A)*P.Y);
	}
	FIntPoint NavCell(FVector2D P) { return FIntPoint(FMath::FloorToInt(P.X/40.), FMath::FloorToInt(P.Y/40.)); }
	FVector2D NavCentre(FIntPoint C) { return FVector2D(C.X*40.+20., C.Y*40.+20.); }
	FVector2D BodyPose(const UForkliftSlamComponent* S, const UForkliftNavigationSensorComponent* L)
	{
		const FVector Offset = L->GetRelativeLocation();
		const double Now=L->GetWorld()->GetTimeSeconds();
		return S->GetPredictedPosition(Now) - NavRotate(FVector2D(Offset.X,Offset.Y), S->GetPredictedYaw());
	}
}

FVector2D AAutomatedForklift::GetNavigationMapPose() const
{
 const auto* S = FindComponentByClass<UForkliftSlamComponent>();
 if (!S || !NavigationSensor) return FVector2D::ZeroVector;
 if (bUsingFactoryOdometry && FactoryPoseGeneration == S->GetMapGeneration())
 {
  const FVector2D WorldPosition(GetActorLocation().X, GetActorLocation().Y);
  return NavRotate(WorldPosition - FactoryMapOriginInWorld, -FactoryMapToWorldYaw);
 }
 return BodyPose(S, NavigationSensor);
}

float AAutomatedForklift::GetNavigationMapHeading() const
{
 const auto* S = FindComponentByClass<UForkliftSlamComponent>();
 return S ? GetNavigationHeading(*S) : 0.f;
}

void AAutomatedForklift::BeginTransportUnload(int32 StationIndex)
{
 if (!bIsLoaded || SupportedLoadActors.IsEmpty()) return;
 TransportUnloadTarget = SupportedLoadActors[0];
 bTransportUnloadGroundVerified = false;
 bTransportUnloadWithdrawalComplete = false;
 TransportStation = StationIndex;
 TransportBackOutTargetCm = 200.f;
 bNavigationEscapeBackOut = false;
 TransportPhase = ETransportPhase::Lower;
 TransportPhaseElapsed = 0.f;
 DriveInput = SteerInput = ReachInput = SideShiftInput = 0.f;
 NavigationStatus = TEXT("도착: 팔레트를 바닥에 내려놓는 중");
 UE_LOG(LogTemp, Log, TEXT("Transport unload started at station %d, lift %.1f cm"), StationIndex, LiftCm);
}

void AAutomatedForklift::UpdateTransportAutomation(float Dt)
{
 const bool bSupported = bIsLoaded && !SupportedLoadActors.IsEmpty();
 if (!bSupported && TransportPhase == ETransportPhase::None && !bNavigationActive && PendingWorkStation == INDEX_NONE)
	bTransportHeightAdjusted = false;
 if (TransportPhase == ETransportPhase::None && !bTransportHeightAdjusted && !IsAutoPickupMotionActive() &&
     !bNavigationActive && FMath::IsNearlyZero(LiftInput) &&
     GetWorld()->GetTimeSeconds() >= TransportPickupRetryAt &&
     ((bSupported && IsSupportedLoadFullyInserted()) || (!bSupported && IsGroundPalletReadyForLift())))
 {
  bTransportPickupContactPending = !bSupported;
  TransportPhase = ETransportPhase::Raise;
  TransportPhaseElapsed = 0.f;
  NavigationStatus = bTransportPickupContactPending ? TEXT("포크 완전 삽입 확인: 자동 인양 시작") : TEXT("운반 높이 조절 시작");
 }
 if (TransportPhase == ETransportPhase::None) return;
 TransportPhaseElapsed += Dt;
 DriveInput = SteerInput = LiftInput = ReachInput = SideShiftInput = 0.f;
 if (TransportPhase == ETransportPhase::PickupWithdraw)
 {
  const float BackedCm = FVector::DotProduct(TransportBackOutStart - GetActorLocation(), GetActorForwardVector());
  if (!bSupported) { TransportPhase = ETransportPhase::None; NavigationStatus = TEXT("출고 후진 중지: 팔레트 지지 상실"); return; }
  if (BackedCm >= TransportBackOutTargetCm)
  {
   TransportPhase = ETransportPhase::Raise;
   TransportPhaseElapsed = 0.f;
   NavigationStatus = TEXT("선반 이탈 완료: 포크를 운반 높이로 내리는 중");
   return;
  }
  if (TransportPhaseElapsed > 25.f || (TransportPhaseElapsed > 2.f && FMath::Abs(CurrentForwardSpeedCmPerSec) < 2.f))
  { TransportPhase = ETransportPhase::None; NavigationStatus = TEXT("출고 후진 중지: 후방 통로 확인 필요"); return; }
  DriveInput = -20.f / FMath::Max(1.f, Motion.ReverseSpeedCmPerSec);
  NavigationStatus = FString::Printf(TEXT("출고 팔레트 인양 후 직선 후진 %.0f/%.0fcm"), BackedCm, TransportBackOutTargetCm);
  return;
 }
 if (TransportPhase == ETransportPhase::Raise)
 {
  if (bSupported) { bTransportPickupContactPending = false; TransportSupportLossSeconds = 0.f; }
  if (bTransportPickupContactPending && !bSupported)
  {
   if (LiftCm >= 12.f || TransportPhaseElapsed > 3.f)
   {
    TransportPhase = ETransportPhase::None;
    bTransportPickupContactPending = false;
    TransportPickupRetryAt = GetWorld()->GetTimeSeconds() + 3.f;
    NavigationStatus = TEXT("자동 인양 중지: 팔레트 지지 확인 실패 — 포크 위치 확인 필요");
    return;
   }
   LiftInput = 0.35f;
   NavigationStatus = FString::Printf(TEXT("완전 삽입 확인: 팔레트 접촉 인양 %.1fcm"), LiftCm);
   return;
  }
  if (!bSupported)
  {
   // A descending fork can briefly outrun the Chaos pallet. Hold the fork
   // until physical contact returns instead of lowering out from under it.
   if (TransportSupportLossSeconds <= 0.f)
    UE_LOG(LogTemp, Warning, TEXT("[OUTBOUND_LOWER_SUPPORT] contact lost lift=%.1fcm reach=%.1fcm elapsed=%.1fs truck=%s"),
     LiftCm, ReachCm, TransportPhaseElapsed, *GetActorLocation().ToString());
   TransportSupportLossSeconds += Dt;
   if (TransportSupportLossSeconds < 1.5f)
   {
    NavigationStatus = FString::Printf(TEXT("운반 높이 조절 대기: 팔레트 지지 재확인 %.1f/1.5초"), TransportSupportLossSeconds);
    return;
   }
   if (PendingWorkStation != INDEX_NONE)
   {
    PendingWorkStation = PendingRackSlot = INDEX_NONE;
    bTransportHeightAdjusted = false;
    TransportPhase = ETransportPhase::None;
    NavigationStatus = TEXT("이동 준비 중지: 팔레트가 포크에서 벗어났습니다");
    UE_LOG(LogTemp, Warning, TEXT("Delivery preparation stopped: load support was lost for %.2fs"), TransportSupportLossSeconds);
    return;
   }
   TransportPhase = ETransportPhase::None; bTransportHeightAdjusted = false; NavigationStatus = TEXT("운반 높이 조절 중지: 팔레트 지지가 1.5초 동안 복구되지 않음"); return;
  }
  const float Difference = 25.f - LiftCm;
  if (FMath::Abs(Difference) <= 1.f)
  {
   TransportPhase = ETransportPhase::None;
   bTransportHeightAdjusted = true;
   NavigationStatus = TEXT("팔레트 운반 높이 25cm 준비 완료");
   UE_LOG(LogTemp, Log, TEXT("Delivery fork ready at %.1fcm; pending station %d slot %d"), LiftCm, PendingWorkStation, PendingRackSlot);
   return;
  }
  if (TransportPhaseElapsed > 25.f)
  {
   if (PendingWorkStation != INDEX_NONE) PendingWorkStation = PendingRackSlot = INDEX_NONE;
   TransportPhase = ETransportPhase::None;
   bTransportHeightAdjusted = false;
   NavigationStatus = TEXT("운반 높이 조절 실패: 포크 이동이 막힘");
   UE_LOG(LogTemp, Warning, TEXT("Delivery preparation stopped: fork remained at %.1fcm after %.1fs supported=%d reach=%.1fcm truck=%s"),
    LiftCm, TransportPhaseElapsed, bSupported, ReachCm, *GetActorLocation().ToString());
   return;
  }
  const float LiftSpeed = Difference < 0.f ? Motion.LoadedLowerSpeedCmPerSec : Motion.LoadedLiftSpeedCmPerSec;
  const float MaxInput = Difference < 0.f ? .3f : 1.f;
  LiftInput = FMath::Sign(Difference) * FMath::Min(MaxInput, FMath::Abs(Difference) / FMath::Max(1.f, LiftSpeed * Dt));
  NavigationStatus = FString::Printf(TEXT("적재 감지: 운반 높이 25cm 조절 중 (현재 %.1fcm)"), LiftCm);
  return;
 }
 if (TransportPhase == ETransportPhase::Lower)
 {
  if (LiftCm > 1.f)
  {
   if (TransportPhaseElapsed > 15.f) { TransportPhase = ETransportPhase::None; NavigationStatus = TEXT("하역 중지: 포크 하강이 막힘"); return; }
   LiftInput = -1.f;
   NavigationStatus = FString::Printf(TEXT("팔레트 하역: 포크 하강 %.1fcm"), LiftCm);
   return;
  }
  TransportPhase = ETransportPhase::Settle;
  TransportPhaseElapsed = 0.f;
 }
 if (TransportPhase == ETransportPhase::Settle)
 {
  if (TransportPhaseElapsed < .5f) { NavigationStatus = TEXT("팔레트 하역: 바닥 안착 확인 중"); return; }
  AActor* Load = TransportUnloadTarget.Get();
  bool bGrounded = false;
  if (Load && GetWorld())
  {
   const FBox Bounds = Load->GetComponentsBoundingBox(true);
   FCollisionQueryParams Query(SCENE_QUERY_STAT(TransportUnloadGround), false, this);
   Query.AddIgnoredActor(Load);
   FCollisionObjectQueryParams Objects;
   Objects.AddObjectTypesToQuery(ECC_WorldStatic);
   FHitResult Ground;
   const FVector Bottom(Bounds.GetCenter().X, Bounds.GetCenter().Y, Bounds.Min.Z);
   const UPrimitiveComponent* Root = Cast<UPrimitiveComponent>(Load->GetRootComponent());
   const bool bSettled = Root && Root->GetPhysicsLinearVelocity().Size() < 5.f;
   bGrounded = Bounds.IsValid && GetWorld()->LineTraceSingleByObjectType(Ground,
      Bottom + FVector(0.f, 0.f, 5.f), Bottom - FVector(0.f, 0.f, 10.f), Objects, Query) && Ground.ImpactNormal.Z > .65f && bSettled;
  }
  if (!bGrounded)
  {
   NavigationStatus = TEXT("하역 정지: 팔레트 바닥 안착 확인 중");
   if (TransportPhaseElapsed > 3.f) { TransportPhase = ETransportPhase::None; NavigationStatus = TEXT("하역 실패: 팔레트 바닥 안착을 확인하지 못함"); }
   return;
  }
  bTransportUnloadGroundVerified = true;
  TransportPhase = ETransportPhase::Retract;
  TransportPhaseElapsed = 0.f;
 }
 if (TransportPhase == ETransportPhase::Retract)
 {
  if (ReachCm > 1.f)
  {
   if (TransportPhaseElapsed > 8.f) { TransportPhase = ETransportPhase::None; NavigationStatus = TEXT("하역 중지: 리치 복귀가 막힘"); return; }
   ReachInput = -1.f;
   NavigationStatus = TEXT("팔레트 하역: 리치 복귀 중");
   return;
  }
  TransportPhase = ETransportPhase::BackOut;
  TransportPhaseElapsed = 0.f;
  TransportBackOutStart = GetActorLocation();
 }
 if (TransportPhase == ETransportPhase::BackOut)
 {
  const float BackedCm = FVector::DotProduct(TransportBackOutStart - GetActorLocation(), GetActorForwardVector());
  if (BackedCm >= TransportBackOutTargetCm)
  {
   TransportPhase = ETransportPhase::None;
   if (bNavigationEscapeBackOut)
   {
    bNavigationEscapeBackOut = false;
    NavigationReplanTime = 0.f;
    NavigationProgressTime = GetWorld()->GetTimeSeconds();
    NavigationStatus = TEXT("충돌 회피 후진 완료: 경로 재계산 중");
   }
   else { bTransportUnloadWithdrawalComplete = bTransportUnloadGroundVerified; NavigationStatus = TEXT("팔레트 하역 완료: 포크 후퇴 및 2m 이탈"); if (TransportCoordinator && bTransportUnloadWithdrawalComplete) TransportCoordinator->FinishJob(true, NavigationStatus); }
   return;
  }
  if (TransportPhaseElapsed > 15.f || (TransportPhaseElapsed > 1.f && FMath::Abs(CurrentForwardSpeedCmPerSec) < 2.f))
  {
   TransportPhase = ETransportPhase::None;
   if (bNavigationEscapeBackOut)
   {
    bNavigationEscapeBackOut = false;
    BeginNavigationRecovery(TEXT("후진 통로도 막힘"));
   }
   else NavigationStatus = TEXT("하역 후진 중지: 후방 통로 충돌 확인 필요");
   return;
  }
  // The former 20 cm/s reverse could time out after 15 seconds while load
  // safety reduced actual speed, then the planner repeatedly stopped/retried.
  const float ReverseSpeed = bNavigationEscapeBackOut && bIsLoaded && TransportBackOutTargetCm <= 160.f ? 45.f : 35.f;
  DriveInput = -ReverseSpeed / FMath::Max(1.f, Motion.ReverseSpeedCmPerSec);
  NavigationStatus = FString::Printf(TEXT("%s: 저속 후진 %.0f/%.0fcm"), bNavigationEscapeBackOut ? TEXT("충돌 회피") : TEXT("팔레트 하역"), BackedCm, TransportBackOutTargetCm);
 }
}
void AAutomatedForklift::GetNavigationDiagnosticLines(TArray<FString>& OutLines) const
{
	const auto* S = FindComponentByClass<UForkliftSlamComponent>();
	const float Now = GetWorld()->GetTimeSeconds();
	if (TransportCoordinator) { OutLines.Add(TransportCoordinator->GetConnectionStatus()); OutLines.Add(TransportCoordinator->GetBatteryDiagnostic()); }
	OutLines.Add(FString::Printf(TEXT("주행 상태: %s"), bNavigationActive ? TEXT("자동 주행 활성") : TEXT("정지 / 수동")));
	OutLines.Add(FString::Printf(TEXT("실제 속도 %.2f m/s | 명령 %.2f m/s"), CurrentForwardSpeedCmPerSec / 100.f, TargetForwardSpeedCmPerSec / 100.f));
	OutLines.Add(bNavigationGoalSet && S && NavigationSensor ? FString::Printf(TEXT("목표까지 %.2f m | 경로점 %d"), FVector2D::Distance(GetNavigationMapPose(), NavigationGoal) / 100.f, NavigationRoute.Num()) : TEXT("목표: 미지정"));
	OutLines.Add(bUsingFactoryOdometry ? TEXT("위치 기준: 시뮬레이터 보조 (SLAM 추적 손실)") : TEXT("위치 기준: SLAM 추정"));
	OutLines.Add(ActiveWorkStation != INDEX_NONE ? TEXT("경로 기준: Factory 실제 지형·선반 좌표") : TEXT("경로 기준: 지도 목표 / 공장 순찰은 실제 지형 보조"));
	OutLines.Add(RackDropPhase != ERackDropPhase::Idle ? TEXT("높이 기준: 등록된 선반 받침면 좌표") : (RackHeightTarget.IsSet() ? TEXT("높이 기준: RGB-D 삽입구 측정") : TEXT("높이 제어: 대기")));
	OutLines.Add(S ? FString::Printf(TEXT("위치 신뢰도 %.0f%% | 추적 %s"), S->GetConfidence() * 100.f, S->IsTrackingFresh(Now) ? TEXT("정상") : TEXT("대기")) : TEXT("SLAM 센서 없음"));
	const double Stamp = NavigationSensor ? NavigationSensor->GetLatestScan().TimestampSeconds : -1.;
	OutLines.Add(Stamp >= 0. ? FString::Printf(TEXT("최근 스캔 %.2f초 전 | 복구 시도 %d/10"), Now - Stamp, NavigationRecoveryAttempts) : TEXT("첫 스캔 대기"));
	OutLines.Add(FString::Printf(TEXT("적재 %s | 포크 높이 %.1fcm | 리치 %.1fcm"),
		(CarriedPallet || bIsLoaded) ? TEXT("감지") : TEXT("미감지"), LiftCm, ReachCm));
	OutLines.Add(FString::Printf(TEXT("상태 / 정지 이유: %s"), *NavigationStatus));
	OutLines.Add(FString::Printf(TEXT("공장 안전: %s"), *SafetyInterlockStatus));
	OutLines.Add(FleetId != INDEX_NONE ? FString::Printf(TEXT("차량 ID F-%02d | 편대 %s"), FleetId + 1, FleetManager.IsValid() ? TEXT("관제 연결") : TEXT("단독")) : TEXT("차량 ID: 미등록"));
	if (!FleetOperationStatus.IsEmpty() && FleetOperationStatus != TEXT("대기"))
		OutLines.Add(FString::Printf(TEXT("편대 작업: %s"), *FleetOperationStatus));
}

void AAutomatedForklift::SetFleetIdentity(int32 InFleetId, AForkliftFleetManager* InManager)
{
	FleetId = InFleetId;
	FleetManager = InManager;
	if (FleetId > 0)
	{
		// Preserve the independent RGB-D sensor while reducing the PIE capture
		// load from four simultaneous full-resolution scene-capture pairs.
		PalletSensorCaptureIntervalSeconds = FMath::Max(PalletSensorCaptureIntervalSeconds, .125f);
	}
}

void AAutomatedForklift::SetFleetProtectedRegion(const FBox& Region, bool bEnabled)
{
	bFleetProtectedRegionActive = bEnabled && Region.IsValid;
	FleetProtectedRegion = bFleetProtectedRegionActive ? Region : FBox(ForceInit);
}

bool AAutomatedForklift::TryFleetDeadlockYield(const FString& Reason)
{
	return IsNavigationActive() && TryNavigationBackOut(Reason);
}

int32 AAutomatedForklift::GetDeployedFleetSize() const
{
	const AForkliftFleetManager* Manager = FleetManager.Get();
	return Manager ? Manager->GetFleetSize() : 0;
}

void AAutomatedForklift::ToggleFleetOperation()
{
	if (AForkliftFleetManager* Manager = FleetManager.Get())
	{
		Manager->ToggleFleetOperation(this);
	}
	else
	{
		NavigationStatus = TEXT("편대 관제기를 찾을 수 없습니다");
		UE_LOG(LogTemp, Warning, TEXT("[FORKLIFT_FLEET] No fleet manager registered for %s."), *GetName());
	}
}

void AAutomatedForklift::StopFleetWork()
{
	CancelAutoPickup(TEXT("편대 작업 중단"), false);
	StopNavigation();
}

bool AAutomatedForklift::TryNavigationBackOut(const FString& Reason)
{
 if (TransportPhase != ETransportPhase::None || NavigationEscapeAttempts >= 10 || !GetWorld()) return false;
 const FVector ReverseDelta = -GetActorForwardVector() * 30.f;
 FHitResult Hit;
 if (SweepForkliftBody(ReverseDelta, TEXT("navigation reverse body clearance"), Hit, false)) return false;
 for (UBoxComponent* Part : {LeftSupportLegCollision.Get(), RightSupportLegCollision.Get(), LeftMastRailCollision.Get(), RightMastRailCollision.Get(), MastTopCrossbarCollision.Get()})
  if (SweepForkliftPart(Part, ReverseDelta, TEXT("navigation reverse part clearance"), Hit) ||
      SweepForkPartAgainstFixedObstacle(Part, ReverseDelta, TEXT("navigation reverse fixed clearance"), Hit)) return false;
 for (UBoxComponent* Tine : {LeftForkCollision.Get(), RightForkCollision.Get()})
  if (SweepForkPartAgainstFixedObstacle(Tine, ReverseDelta, TEXT("navigation reverse fork clearance"), Hit)) return false;
 if (SweepCarriedPallet(ReverseDelta, TEXT("navigation reverse load clearance"), Hit)) return false;
 ++NavigationEscapeAttempts;
 bNavigationEscapeBackOut = true;
 TransportBackOutTargetCm = 200.f;
 TransportBackOutStart = GetActorLocation();
 TransportPhaseElapsed = 0.f;
 TransportPhase = ETransportPhase::BackOut;
 DriveInput = SteerInput = 0.f;
 NavigationStatus = FString::Printf(TEXT("충돌 회피 %d/10: 2m 후진 후 경로 재계산 — %s"), NavigationEscapeAttempts, *Reason);
 UE_LOG(LogTemp, Warning, TEXT("Navigation back-out %d/10: %s"), NavigationEscapeAttempts, *Reason);
 return true;
}
void AAutomatedForklift::BeginNavigationRecovery(const FString& Reason)
{
	DriveInput = SteerInput = 0.f;
	if (NavigationRecoveryStart >= 0.f) return;
	if (NavigationRecoveryAttempts >= 10)
	{
		StopNavigation();
		NavigationStatus = FString::Printf(TEXT("복구 중지: %s — 주변 통로 확인 후 다시 시작"), *Reason);
		return;
	}
	++NavigationRecoveryAttempts;
	NavigationRecoveryStart = GetWorld()->GetTimeSeconds();
	const auto* S = FindComponentByClass<UForkliftSlamComponent>();
	NavigationRecoveryScan = S ? S->GetScanCount() : 0;
	NavigationRecoveryReason = Reason;
	// Replan from observed occupancy; a stalled turn is not obstacle evidence.
	NavigationRoute.Reset();
	NavigationStatus = FString::Printf(TEXT("복구 %d/10: 정지 후 주변 재스캔 — %s"), NavigationRecoveryAttempts, *Reason);
	UE_LOG(LogTemp, Log, TEXT("Navigation recovery %d: %s"), NavigationRecoveryAttempts, *Reason);
}

void AAutomatedForklift::StopNavigation()
{
	FactoryServiceGoal.Reset(); FactoryServiceHeading.Reset(); DockingRoute.Reset(); bDockingModeActive = false; bServiceUnload = false;
	NavigationPickupTarget.Reset();
	bNavigationPickupTask = false;
	bNavigationPickupPrestage = false;
	bNavigationPickupTurnStage = false;
	bRackApproachPrestage = false;
	bRackApproachCenterlineStage = false;
	bRackAlignmentBacking = false;
	bNavigationPickupLowering = false;
	NavigationPickupLiftCommand = 0.f;
	RackDropPhase = ERackDropPhase::Idle;
	RackHeightTarget.Reset();
	RackHeightCommand = 0.f;
	if (TransportPhase != ETransportPhase::None)
	{
		TransportPhase = ETransportPhase::None;
		DriveInput = SteerInput = LiftInput = ReachInput = SideShiftInput = 0.f;
	}
	if (bNavigationActive) DriveInput = SteerInput = 0.f;
	bNavigationActive = false;
	bUsingFactoryOdometry = false;
	PendingWorkStation = INDEX_NONE;
	PendingRackSlot = INDEX_NONE;
	NavigationRecoveryStart = -1.f;
	NavigationRoute.Reset();
	bNavigationGoalSet=false;
	bNavigationGoalIsManual=false;
	bFleetPickupGoal=false;
	ActiveWorkStation = INDEX_NONE;
	NavigationStatus = TEXT("자동 탐색 중지");
}

bool AAutomatedForklift::GetPickupPrepositionLift(AActor* Pallet, float& OutLift) const
{
	if (!IsValid(Pallet) || !LeftForkCollision || !RightForkCollision) return false;
	// Fit the full tine into the opening, not against the pallet's floor-facing
	// underside. Ground pallets can be reachable at zero lift even when the
	// old underside + 2 cm estimate would require a negative lift stroke.
	float OpeningBottom, OpeningTop;
	if (const APallet* Standard = Cast<APallet>(Pallet))
	{
		OpeningBottom = Standard->GetActorTransform().TransformPosition(FVector(0, 0, 1.f)).Z;
		OpeningTop = Standard->GetForkSupportSurfaceWorldZ();
	}
	else if (Pallet->IsA<AWoodPallet>())
	{
		OpeningBottom = Pallet->GetActorTransform().TransformPosition(FVector(0, 0, 1.75f)).Z;
		OpeningTop = Pallet->GetActorTransform().TransformPosition(FVector(0, 0, 11.75f)).Z;
	}
	else return false;
	const FBox Left = LeftForkCollision->Bounds.GetBox(), Right = RightForkCollision->Bounds.GetBox();
	const float MinLift = FMath::Max(0.f, LiftCm + OpeningBottom + .5f - FMath::Min(Left.Min.Z, Right.Min.Z));
	const float MaxLift = FMath::Min(RequiredLiftStrokeCm, LiftCm + OpeningTop - .5f - FMath::Max(Left.Max.Z, Right.Max.Z));
	if (!FMath::IsFinite(MinLift) || !FMath::IsFinite(MaxLift) || MinLift > MaxLift) return false;
	OutLift = (MinLift + MaxLift) * .5f;
	return true;
}

bool AAutomatedForklift::StartNavigationToSelectedPallet(AActor* Pallet, bool bMonitorAssigned)
{
	const auto* Slam = FindComponentByClass<UForkliftSlamComponent>();
	if (!GetWorld() || !IsValid(Pallet) || (!Pallet->IsA<APallet>() && !Pallet->IsA<AWoodPallet>())) return false;
	if (bIsLoaded || !SupportedLoadActors.IsEmpty()) { NavigationStatus = TEXT("대상 집기 불가: 적재물을 먼저 내려놓으세요"); return false; }
	if (!Slam || !NavigationSensor || !NavigationSensor->bScanEnabled || !Slam->IsTrackingFresh(GetWorld()->GetTimeSeconds()))
	{ NavigationStatus = TEXT("대상 이동 대기: LiDAR와 안정적인 SLAM 추적이 필요합니다"); return false; }
	// Pallet local X is the direction of its two through openings.  Use the
	// nearer face only for a staging goal; final geometry comes from RGB-D.
	const FVector PalletPosition = Pallet->GetActorLocation();
	// The shelf height is handled after arrival, before RGB-D search; do not
	// reject a selected pallet simply because it is above the chassis.
	if (!LeftForkCollision || !RightForkCollision) { NavigationStatus = TEXT("포크 높이를 확인할 수 없습니다"); return false; }
	float PlannedLift = 0.f;
	if (!GetPickupPrepositionLift(Pallet, PlannedLift))
	{ NavigationStatus = TEXT("선택한 파레트의 예비 높이가 리프트 범위 밖입니다"); return false; }
	FVector Axis = Pallet->GetActorForwardVector().GetSafeNormal2D();
	if (Axis.IsNearlyZero()) { NavigationStatus = TEXT("대상 삽입면 방향을 확인할 수 없습니다"); return false; }
	// Inbound floor bays have an aisle on their +Y side. Choosing the nearer
	// face after the truck has passed a bay can point the forks toward the wall
	// and make the final planner reverse in place.
	const float Side = Pallet->ActorHasTag(TEXT("TransportInbound"))
		? (Axis.Y >= 0.f ? 1.f : -1.f)
		: (FVector::DotProduct(GetActorLocation() - PalletPosition, Axis) >= 0.f ? 1.f : -1.f);
	const FVector Outward = Axis * Side;
	FVector StagingWorld = PalletPosition + Outward * 400.f;
	StagingWorld.Z = GetActorLocation().Z;
	// Keep one world-to-map transform for the entire assigned pickup route.
	// Re-anchoring it from drifting SLAM estimates each frame moves a fixed
	// map goal in world space and eventually makes the route unreachable.
	FactoryPoseGeneration = Slam->GetMapGeneration();
	FactoryMapToWorldYaw = FMath::DegreesToRadians(GetActorRotation().Yaw) - Slam->GetPredictedYaw();
	const FVector2D WorldPosition(GetActorLocation().X, GetActorLocation().Y);
	FactoryMapOriginInWorld = WorldPosition - NavRotate(BodyPose(Slam, NavigationSensor), FactoryMapToWorldYaw);
	bUsingFactoryOdometry = true;
	const float MapToWorldYaw = FMath::DegreesToRadians(GetActorRotation().Yaw) - GetNavigationHeading(*Slam);
	const FVector WorldDelta = StagingWorld - GetActorLocation();
	const FVector2D StagingMap = GetNavigationMapPose() + NavRotate(FVector2D(WorldDelta.X, WorldDelta.Y), -MapToWorldYaw);
	const FVector ApproachForward = -Outward;
	const FVector ApproachRight(-ApproachForward.Y, ApproachForward.X, 0.f);
	const float CenterlineOffset = FMath::Abs(FVector::DotProduct(GetActorLocation() - StagingWorld, ApproachRight));
	const float InitialHeadingError = FMath::Abs(FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw, ApproachForward.Rotation().Yaw));
	const FVector PrestageWorld = StagingWorld + Outward * 700.f;
	const bool bPrestageAhead = FVector::DotProduct(PrestageWorld - GetActorLocation(), ApproachForward) > 100.f;
	const bool bNeedsPrestage = bPrestageAhead &&
		(FVector::Dist2D(GetActorLocation(), StagingWorld) > 900.f ||
		CenterlineOffset > 250.f || InitialHeadingError > 45.f);
	const FVector PrestageDelta = PrestageWorld - GetActorLocation();
	const FVector2D PrestageMap = GetNavigationMapPose() + NavRotate(FVector2D(PrestageDelta.X, PrestageDelta.Y), -MapToWorldYaw);
	bool bNeedsTurnStage = bNeedsPrestage && FVector::Dist2D(GetActorLocation(), PrestageWorld) > 1400.f;
	const FVector SideVector(Outward.Y, -Outward.X, 0.f);
	const float TurnSide = FVector::DotProduct(GetActorLocation() - PrestageWorld, SideVector) >= 0.f ? 1.f : -1.f;
	FVector TurnWorld = PrestageWorld + Outward * 500.f + SideVector * TurnSide * 700.f;
	if (bNeedsTurnStage)
	{
		const float Clearance = FMath::Max(GetNavigationHalfWidth() + 100.f, 100.f);
		const FVector Alternate = PrestageWorld + Outward * 500.f - SideVector * TurnSide * 700.f;
		if (!IsFactoryAisleClear(TurnWorld, Clearance))
		{
			if (IsFactoryAisleClear(Alternate, Clearance)) TurnWorld = Alternate;
			else bNeedsTurnStage = false; // Route directly to the checked prestage.
		}
	}
	const FVector TurnDelta = TurnWorld - GetActorLocation();
	const FVector2D TurnMap = GetNavigationMapPose() + NavRotate(FVector2D(TurnDelta.X, TurnDelta.Y), -MapToWorldYaw);
	// The staging point is an explicit factory task. Plan through checked floor
	// aisles even when the SLAM grid has not explored the distant inbound bay.
	bNavigationPickupTask = true;
	bNavigationPickupPrestage = bNeedsPrestage;
	bNavigationPickupTurnStage = bNeedsTurnStage;
	NavigationPickupTarget = Pallet;
	if (!SetNavigationGoalInMap(bNeedsTurnStage ? TurnMap : (bNeedsPrestage ? PrestageMap : StagingMap)) || !bNavigationActive || !bNavigationGoalSet)
	{
		bNavigationPickupTask = false;
		NavigationPickupTarget.Reset();
		return false;
	}
	// The generic map-click goal is snapped to a 40 cm cell centre.  Keep the
	// pallet staging point precise and replan so that grid quantisation does not
	// leave a lateral offset before the final heading alignment.
	const FVector2D RequestedPickupGoal = bNeedsTurnStage ? TurnMap : (bNeedsPrestage ? PrestageMap : StagingMap);
	const bool bApproachGoalShifted = FVector2D::Distance(NavigationGoal, NavCentre(NavCell(RequestedPickupGoal))) > 2.f;
	if (!bApproachGoalShifted) NavigationGoal = RequestedPickupGoal;
	NavigationPickupPrestageGoal = bNeedsPrestage && !bNeedsTurnStage ? NavigationGoal : PrestageMap;
	NavigationPickupFinalGoal = StagingMap;
	bNavigationPickupPrestage = bNeedsPrestage;
	bNavigationPickupTurnStage = bNeedsTurnStage;
	NavigationRoute.Reset();
	NavigationReplanTime = 0.f;
	NavigationPickupTarget = Pallet;
	MonitorPickupTarget = bMonitorAssigned ? Pallet : nullptr;
	bNavigationPickupTask = true;
	bNavigationPickupLowering = LiftCm > 20.f;
	NavigationPickupLiftCommand = 0.f;
	NavigationPickupLowerProgressLift = LiftCm;
	NavigationPickupLowerProgressTime = GetWorld()->GetTimeSeconds();
	NavigationPickupTargetStart = PalletPosition;
	NavigationPickupTargetStartRotation = Pallet->GetActorQuat();
	NavigationPickupHeadingWorldRad = FMath::Atan2(-Outward.Y, -Outward.X);
	NavigationPickupDiagnosticTime = -BIG_NUMBER;
	NavigationStatus = TEXT("선택 파레트 삽입면 앞 LiDAR 경로 이동 중");
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_TARGET_NAV] start target=%s turn=%s prestage=%s staging=%s heading=%.1f map=(%.1f,%.1f)"), *GetNameSafe(Pallet), bNeedsTurnStage ? *TurnWorld.ToString() : TEXT("none"), bNeedsPrestage ? *PrestageWorld.ToString() : TEXT("none"), *StagingWorld.ToString(), FMath::RadiansToDegrees(NavigationPickupHeadingWorldRad), StagingMap.X, StagingMap.Y);
	return true;
}

bool AAutomatedForklift::SetNavigationGoalFromMapScreen(FVector2D ScreenPosition, float ViewportHeight)
{
	FactoryServiceGoal.Reset(); FactoryServiceHeading.Reset(); DockingRoute.Reset(); bDockingModeActive = false; bServiceUnload = false;
	const FBox2D MapRect = SlamMapRect(ViewportHeight);
	if (!MapRect.IsInside(ScreenPosition)) return false;
	const auto* S = FindComponentByClass<UForkliftSlamComponent>();
	if (!S || !NavigationSensor || !S->bShowMap) return false;
	const float Size = MapRect.GetSize().X;
	const float Scale = Size / 3000.f;
	const FVector2D Centre = MapRect.GetCenter();
	const FVector2D MapPose = S->GetPredictedPosition(GetWorld()->GetTimeSeconds());
	const FVector2D Offset((Centre.Y-ScreenPosition.Y)/Scale,(ScreenPosition.X-Centre.X)/Scale);
	ActiveWorkStation = INDEX_NONE;
	return SetNavigationGoalInMap(MapPose + Offset);
}

bool AAutomatedForklift::IsWorkStationRegistered(int32 Index) const
{
	if (Index < 0 || Index >= WorkStationCount) return false;
	const auto* Slam = FindComponentByClass<UForkliftSlamComponent>();
	return Slam && WorkStations[Index].MapGeneration == Slam->GetMapGeneration();
}

bool AAutomatedForklift::GetWorkStationSlotDeck(int32 Index, int32 Slot, FBox& OutDeck) const
{
	OutDeck.Init();
	if (!IsWorkStationRegistered(Index) || Slot < 0 || Slot >= RackSlotCount) return false;
	const int32 Tier = Slot / RackBayCount;
	const int32 Bay = Slot % RackBayCount;
	const TOptional<FBox>& Deck = Tier == 0 ? RackBayDecks[Index][Bay] : RackUpperDecks[Index][Bay][Tier - 1];
	if (!Deck.IsSet() || !Deck->IsValid) return false;
	OutDeck = Deck.GetValue();
	return true;
}

void AAutomatedForklift::UpdateWorkStationSign(int32 Index, const FVector& Position, const FRotator& Heading)
{
	UTextRenderComponent* Sign = WorkStationSigns[Index].Get();
	if (!Sign)
	{
		Sign = NewObject<UTextRenderComponent>(this);
		AddInstanceComponent(Sign);
		Sign->SetAbsolute(true, true, true);
		Sign->RegisterComponent();
		Sign->SetHorizontalAlignment(EHTA_Center);
		Sign->SetWorldSize(44.f);
		Sign->SetTextRenderColor(Index == 0 ? FColor::Cyan : FColor::Yellow);
		WorkStationSigns[Index] = Sign;
	}
	Sign->SetWorldLocationAndRotation(Position + FRotationMatrix(Heading).GetUnitAxis(EAxis::Y) * (Dimensions.MaximumWidthCm * .5f + 65.f) + FVector(0.f, 0.f, 140.f), Heading + FRotator(0.f, 180.f, 0.f));
	Sign->SetText(FText::FromString(FString::Printf(TEXT("ZONE %c"), TCHAR('A' + Index))));
}

FBox2D AAutomatedForklift::RackMenuButtonRect(float Width, float Height, int32 Slot)
{
	const float Step = FMath::Min(46.f, (Width - 48.f) / 12.f);
	const float X = 24.f + (Slot == RackSlotCount ? 9 : Slot % RackBayCount) * Step;
	const float Y = Height - 342.f + (Slot == RackSlotCount ? 3 : 2 - Slot / RackBayCount) * 32.f;
	return FBox2D(FVector2D(X, Y), FVector2D(X + Step * (Slot == RackSlotCount ? 3.f : 1.f) - 4.f, Y + 28.f));
}

void AAutomatedForklift::GoToStation(int32 Index, int32 Slot, bool bResumingPendingRequest)
{
	FactoryServiceGoal.Reset(); FactoryServiceHeading.Reset(); DockingRoute.Reset(); bDockingModeActive = false; bServiceUnload = false;
	bFleetPickupGoal = false;
	RackDropPhase = ERackDropPhase::Idle;
	RackHeightTarget.Reset();
	RackHeightCommand = 0.f;
	bRackApproachPrestage = false;
	bRackApproachCenterlineStage = false;
	bRackAlignmentBacking = false;
	const auto* Slam = FindComponentByClass<UForkliftSlamComponent>();
	if (Index < 0 || Index >= WorkStationCount || Slot < INDEX_NONE || Slot >= RackSlotCount) return;
	// A new command must recheck the current fork height. The previous transport
	// attempt can have marked this adjusted even if the fork was raised afterward.
	if (!bResumingPendingRequest) bTransportHeightAdjusted = false;
	if (bIsLoaded && !bTransportHeightAdjusted)
	{
		StopNavigation();
		CancelAutoPickup(TEXT("구역 이동 선택"), false);
		ClearAutomaticCommands();
		PendingWorkStation = Index;
		PendingRackSlot = Slot;
		TransportPhase = ETransportPhase::Raise;
		TransportPhaseElapsed = 0.f;
		TransportSupportLossSeconds = 0.f;
		bTransportPickupContactPending = false;
		NavigationStatus = FString::Printf(TEXT("%s 이동 준비: 적재 포크를 운반 높이 25cm로 조절 중"), *WorkStationLabel(Index));
		UE_LOG(LogTemp, Log, TEXT("Work station %d waiting for loaded fork travel height from %.1f cm"), Index, LiftCm);
		return;
	}
	if (bResumingPendingRequest && bIsLoaded && LiftCm > 60.f)
	{
		PendingWorkStation = PendingRackSlot = INDEX_NONE;
		NavigationStatus = FString::Printf(TEXT("이동 준비 중지: 포크가 아직 %.1fcm입니다 (60cm 이하 필요)"), LiftCm);
		UE_LOG(LogTemp, Warning, TEXT("Delivery route rejected: loaded fork is still %.1fcm high"), LiftCm);
		return;
	}
	const FWorkStation& Station = WorkStations[Index];
	if (!Slam || Station.MapGeneration != Slam->GetMapGeneration())
	{
		StopNavigation();
		CancelAutoPickup(TEXT("구역 이동 선택"), false);
		ClearAutomaticCommands();
		PendingWorkStation = Index;
		PendingRackSlot = Slot;
		NextWorkStationSearch = 0.f;
		NavigationStatus = FString::Printf(TEXT("%s 이동 대기: 선반 옆 경로 확인 중 · 정지 버튼으로 취소"), *WorkStationLabel(Index));
		UE_LOG(LogTemp, Log, TEXT("Work station %d requested while mapping"), Index);
		return;
	}
	if (Slot != INDEX_NONE)
	{
		if (bIsLoaded && NavigationSensor)
		{
			FactoryPoseGeneration = Slam->GetMapGeneration();
			FactoryMapToWorldYaw = FMath::DegreesToRadians(GetActorRotation().Yaw) - Slam->GetPredictedYaw();
			const FVector2D WorldPosition(GetActorLocation().X, GetActorLocation().Y);
			FactoryMapOriginInWorld = WorldPosition - NavRotate(BodyPose(Slam, NavigationSensor), FactoryMapToWorldYaw);
			bUsingFactoryOdometry = true;
		}
		const TOptional<FBox>& Bay = RackBayDecks[Index][Slot % RackBayCount];
		if (!Bay.IsSet() || !NavigationSensor)
		{
			StopNavigation();
			NavigationStatus = TEXT("선반 위치를 찾지 못했습니다");
			return;
		}
		const FVector Origin = GetActorLocation();
		const float MapToWorldYaw = FMath::DegreesToRadians(GetActorRotation().Yaw) - Slam->GetPredictedYaw();
		const float Radius = FMath::Max(GetNavigationHalfWidth() + 25.f, 100.f);
		double BestDistance = TNumericLimits<double>::Max();
		for (const float Side : {-1.f, 1.f})
		{
			// Leave room for the carried pallet and the turning arc before the
			// rack. The rack-drop controller advances the load after alignment.
			const float Standoff = Radius + (bIsLoaded ? 310.f : 160.f);
			const FVector Candidate((Side < 0.f ? Bay->Min.X : Bay->Max.X) + Side * Standoff,
				Bay->GetCenter().Y, Origin.Z);
			const double Distance = FVector::DistSquared2D(Candidate, Origin);
			if (Distance >= BestDistance || !IsFactoryAisleClear(Candidate, Radius)) continue;
			const FVector Delta = Candidate - Origin;
			RackApproach = {BodyPose(Slam, NavigationSensor) + NavRotate(FVector2D(Delta.X, Delta.Y), -MapToWorldYaw),
				Candidate, Side > 0.f ? UE_PI : 0.f, Slam->GetMapGeneration()};
			BestDistance = Distance;
		}
		if (BestDistance == TNumericLimits<double>::Max())
		{
			StopNavigation();
			NavigationStatus = TEXT("선반 앞 이동 불가: 통로가 막혀 있습니다");
			return;
		}
		UE_LOG(LogTemp, Warning, TEXT("[RACK_APPROACH] station=%d slot=%d from=%s goal=%s heading=%.1f bay=%s"),
			Index, Slot, *Origin.ToString(), *RackApproach.WorldPosition.ToString(), FMath::RadiansToDegrees(RackApproach.Heading), *Bay->ToString());
	}
	ActiveRackSlot = Slot;
	FVector2D RequestedGoal = Slot == INDEX_NONE ? Station.Position : RackApproach.Position;
	if (Slot != INDEX_NONE && bIsLoaded && FVector::Dist2D(GetActorLocation(), RackApproach.WorldPosition) > 500.f)
	{
		const FVector ApproachForward(FMath::Cos(RackApproach.Heading), FMath::Sin(RackApproach.Heading), 0.f);
		const FVector Lateral(-ApproachForward.Y, ApproachForward.X, 0.f);
		const float LateralError = FVector::DotProduct(GetActorLocation() - RackApproach.WorldPosition, Lateral);
		const float HeadingError = FMath::Abs(FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw, RackApproach.Heading * 180.f / PI));
		// Establish the centreline while there is still turning room in the aisle.
		if (FMath::Abs(LateralError) > 120.f || HeadingError > 12.f)
		{
			const float LateralSide = LateralError >= 0.f ? 1.f : -1.f;
			const float AisleOffset = FMath::Clamp(FMath::Abs(LateralError) * .5f, 250.f, 750.f);
			const FVector PrestageWorld = RackApproach.WorldPosition - ApproachForward * 250.f + Lateral * LateralSide * AisleOffset;
			const float MapToWorldYaw = FMath::DegreesToRadians(GetActorRotation().Yaw) - Slam->GetPredictedYaw();
			const FVector PrestageDelta = PrestageWorld - RackApproach.WorldPosition;
			RequestedGoal = RackApproach.Position + NavRotate(FVector2D(PrestageDelta.X, PrestageDelta.Y), -MapToWorldYaw);
			RackApproachFinalGoal = RackApproach.Position;
			bRackApproachPrestage = true;
			UE_LOG(LogTemp, Warning, TEXT("[RACK_PRESTAGE] station=%d slot=%d via=%s final=%s"), Index, Slot,
				*PrestageWorld.ToString(), *RackApproach.WorldPosition.ToString());
		}
	}
	const bool bGoalAccepted = SetNavigationGoalInMap(RequestedGoal, Index);
	if (!bGoalAccepted) bRackApproachPrestage = false;
	// The loaded forks are still inside the receiving bay immediately after
	// pickup. Back straight out before choosing a turning arc toward the rack.
	// This avoids the local planner alternating left/right while the load is
	// boxed in by the adjacent pallet and bay edge.
	if (bGoalAccepted && bIsLoaded && !SupportedLoadActors.IsEmpty() &&
		FVector::Dist2D(GetActorLocation(), AutoInsertionStartLocation) < 300.f &&
		TransportPhase == ETransportPhase::None &&
		TryNavigationBackOut(TEXT("적재 직후 직선 후진으로 회전 공간 확보")))
	{
		const bool bInboundLoad = SupportedLoadActors.ContainsByPredicate([](const TWeakObjectPtr<AActor>& Actor)
		{
			return Actor.IsValid() && Actor->ActorHasTag(TEXT("TransportInbound"));
		});
		TransportBackOutTargetCm = bInboundLoad ? 160.f : 220.f;
		NavigationEscapeAttempts = FMath::Max(0, NavigationEscapeAttempts - 1);
		NavigationStatus = FString::Printf(TEXT("적재 후 직선 후진: 회전 공간 확보 %.0fcm"), TransportBackOutTargetCm);
	}
	// A loaded player delivery to D-20 reserves that slot and dispatches the
	// separate patrol forklifts to other stocked slots.
	// Other forklifts remain parked until they receive their own assigned work.
	UE_LOG(LogTemp, Log, TEXT("Work station %d: %s"), Index, *NavigationStatus);
}

void AAutomatedForklift::GoToServicePoint(const FVector& WorldGoal, bool bUnload)
{
	const auto* Slam = FindComponentByClass<UForkliftSlamComponent>();
	if (!Slam || !NavigationSensor) return;
	DockingRoute.Reset(); bDockingModeActive = false;
	FactoryServiceGoal = WorldGoal;
    bServiceUnload = bUnload;
	FactoryServiceHeading = -90.f;
	const FVector Delta = WorldGoal - GetActorLocation();
	const float Yaw = FMath::DegreesToRadians(GetActorRotation().Yaw) - GetNavigationHeading(*Slam);
	SetNavigationGoalInMap(GetNavigationMapPose() + NavRotate(FVector2D(Delta.X, Delta.Y), -Yaw));
	if (bNavigationActive && bUnload && bIsLoaded && !SupportedLoadActors.IsEmpty() &&
		FVector::Dist2D(GetActorLocation(), AutoInsertionStartLocation) < 300.f &&
		TransportPhase == ETransportPhase::None &&
		TryNavigationBackOut(TEXT("출고 적재 직후 선반에서 직선 후진")))
	{
		TransportBackOutTargetCm = 220.f;
		NavigationEscapeAttempts = 0;
		NavigationStatus = TEXT("출고 적재 후 직선 후진: 선반에서 이탈 중");
	}
	if (!bNavigationActive) { FactoryServiceGoal.Reset(); FactoryServiceHeading.Reset(); DockingRoute.Reset(); bDockingModeActive = false; bServiceUnload = false; }
}

bool AAutomatedForklift::GoToFleetPickupPoint(const FVector& WorldPoint)
{
	const UForkliftSlamComponent* Slam = FindComponentByClass<UForkliftSlamComponent>();
	if (!Slam || !NavigationSensor || !NavigationSensor->bScanEnabled)
	{
		NavigationStatus = TEXT("공급 구역 이동 대기: LiDAR 센서 확인 필요");
		return false;
	}
	if (!Slam->IsTrackingFresh(GetWorld()->GetTimeSeconds()))
	{
		NavigationStatus = TEXT("공급 구역 이동 대기: SLAM 위치 추적 중");
		return false;
	}
	const FVector2D Start = BodyPose(Slam, NavigationSensor);
	ResolveWorkStations(*Slam, Start);
	const float MapToWorldYaw = FMath::DegreesToRadians(GetActorRotation().Yaw) - Slam->GetPredictedYaw();
	const FVector2D WorldDelta(WorldPoint.X - GetActorLocation().X, WorldPoint.Y - GetActorLocation().Y);
	bFleetPickupGoal = true;
	FleetPickupHeadingWorldRadians = 0.f;
	SetNavigationGoalInMap(Start + NavRotate(WorldDelta, -MapToWorldYaw));
	if (HasNavigationGoal()) return true;
	bFleetPickupGoal = false;
	NavigationStatus = TEXT("공급 구역 이동 대기: 접근 경로 확인 실패");
	return false;
}

bool AAutomatedForklift::SetNavigationGoalInMap(FVector2D Goal, int32 StationIndex)
{
	const auto* S = FindComponentByClass<UForkliftSlamComponent>();
	if (!S || !NavigationSensor || !NavigationSensor->bScanEnabled) { NavigationStatus = TEXT("목표 주행 불가: LiDAR 센서 꺼짐"); return false; }
	CancelAutoPickup(TEXT("목표 주행 선택"), false);
	ClearAutomaticCommands();
	DriveInput = SteerInput = 0.f;
	const FIntPoint GoalCell = NavCell(Goal);
	NavigationGoal = StationIndex == INDEX_NONE ? NavCentre(GoalCell) : Goal;
	ActiveWorkStation = StationIndex;
	if (StationIndex == INDEX_NONE) ActiveRackSlot = INDEX_NONE;
	PendingWorkStation = INDEX_NONE;
	bNavigationGoalIsManual = true;
	bNavigationGoalSet = true;
	bNavigationActive = true;
	NavigationRecoveryStart = -1.f;
	NavigationRecoveryAttempts = 0;
	NavigationEscapeAttempts = 0;
	NavigationAvoidUntil.Reset();
	NavigationRoute.Reset();
	NavigationMapGeneration = S->GetMapGeneration();
	NavigationTrackingWaitStart = -1.f;
	NavigationReplanTime = 0.f;
	NavigationProgressTime = GetWorld()->GetTimeSeconds();
	if (!S->IsTrackingFresh(GetWorld()->GetTimeSeconds()))
	{
		NavigationStatus = TEXT("목표 설정됨: SLAM 위치 추적 대기");
		return true;
	}
	const FVector2D Start = BodyPose(S,NavigationSensor);
	if (FVector2D::Distance(Start, NavigationGoal) >= 30.f && !PlanNavigationRoute(Start))
	{
		// A loaded truck can be too close to the inbound pallet for the
		// first route to exist. Keep the accepted station goal while backing
		// straight into the aisle; UpdateNavigation replans after back-out.
		if ((StationIndex != INDEX_NONE || (FactoryServiceGoal.IsSet() && bServiceUnload)) && bIsLoaded && !SupportedLoadActors.IsEmpty() &&
			FVector::Dist2D(GetActorLocation(), AutoInsertionStartLocation) < 300.f &&
			TryNavigationBackOut(TEXT("적재 직후 경로 확보")))
		{
			const bool bInboundLoad = SupportedLoadActors.ContainsByPredicate([](const TWeakObjectPtr<AActor>& Actor)
			{
				return Actor.IsValid() && Actor->ActorHasTag(TEXT("TransportInbound"));
			});
			TransportBackOutTargetCm = bInboundLoad ? 160.f : 220.f;
			NavigationEscapeAttempts = 0;
			NavigationStatus = FString::Printf(TEXT("적재 후 %.0fcm 후진: 경로 확보 후 재계산"), TransportBackOutTargetCm);
			return true;
		}
		bNavigationActive = false;
	bUsingFactoryOdometry = false;
	PendingWorkStation = INDEX_NONE;
		bNavigationGoalSet = false;
		bNavigationGoalIsManual = false;
		NavigationStatus = StationIndex == INDEX_NONE ? TEXT("목표 불가: 지도에서 탐색된 빈 구역을 선택하세요") : TEXT("구역 이동 불가: 현재 적재 폭으로 통과할 경로가 없습니다");
		return false;
	}
	NavigationReplanTime = GetWorld()->GetTimeSeconds()+1.f;
	NavigationProgressPosition = Start;
	NavigationProgressTime = GetWorld()->GetTimeSeconds();
	NavigationStatus = TEXT("목표 경로 설정: LiDAR 지도 경로 주행");
	return true;
}

void AAutomatedForklift::ToggleNavigation()
{
	if (IsNavigationActive() || PendingWorkStation != INDEX_NONE) { StopNavigation(); return; }
	CancelAutoPickup(TEXT("자동 탐색 선택"), false);
	ClearAutomaticCommands();
	const auto* S=FindComponentByClass<UForkliftSlamComponent>();
	if (S && NavigationMapGeneration!=S->GetMapGeneration()) { ExplorationVisited.Reset(); ExplorationBlockedUntil.Reset(); }
	NavigationMapGeneration=S ? S->GetMapGeneration() : -1;
	bNavigationActive=true;
	NavigationRecoveryStart=-1.f;
	NavigationRecoveryAttempts=0;
	NavigationAvoidUntil.Reset();
	bNavigationGoalIsManual=false;
	bNavigationGoalSet=false;
	NavigationRoute.Reset();
	ExplorationBlockedGoals=0;
	NavigationTrackingWaitStart=-1.f;
	NavigationStatus=TEXT("랜덤 순찰: 센서와 지도 준비 중");
}
float AAutomatedForklift::GetNavigationHalfWidth() const
{
	double Width = Dimensions.MaximumWidthCm * .5f;
	TArray<UBoxComponent*> LoadShapes;
	GetSupportedPalletShapes(LoadShapes);
	for (const UBoxComponent* Shape : LoadShapes)
	{
		const FBox LoadBounds = Shape->CalcBounds(Shape->GetComponentTransform().GetRelativeTransform(GetActorTransform())).GetBox();
		Width = FMath::Max(Width, FMath::Max(FMath::Abs(LoadBounds.Min.Y), FMath::Abs(LoadBounds.Max.Y)));
	}
	return static_cast<float>(Width);
}

bool AAutomatedForklift::IsFactoryAisleClear(const FVector& Position, float Radius) const
{
	FCollisionQueryParams Params(SCENE_QUERY_STAT(FactoryAisle), false, this);
	if (CarriedPallet) Params.AddIgnoredActor(CarriedPallet.Get());
	for (const auto& Pallet : SupportedLoadActors) if (Pallet.IsValid()) Params.AddIgnoredActor(Pallet.Get());
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_WorldStatic);
	Objects.AddObjectTypesToQuery(ECC_WorldDynamic);
	Objects.AddObjectTypesToQuery(ECC_PhysicsBody);
	FHitResult Floor;
	if (!GetWorld()->LineTraceSingleByObjectType(Floor, Position + FVector(0, 0, 20), Position - FVector(0, 0, 120), Objects, Params) ||
		Floor.ImpactNormal.Z < .9f || FMath::Abs(Floor.ImpactPoint.Z - (GetActorLocation().Z - BodyCollision->GetScaledBoxExtent().Z)) > 15.f)
		return false;

	return !GetWorld()->OverlapAnyTestByObjectType(Floor.ImpactPoint + FVector(0, 0, 135), FQuat::Identity,
		Objects, FCollisionShape::MakeBox(FVector(Radius, Radius, 125.f)), Params);
}

void AAutomatedForklift::ScanRackRows()
{
	if (!bRackRowsScanned)
	{
		bRackRowsScanned = true;
		for (FBox& Row : RackRows) Row.Init();
		constexpr int32 BayCount = 12;
		constexpr int32 TierCount = 3;
		TArray<FBox> Decks[WorkStationCount][BayCount];
		for (TActorIterator<AStaticMeshActor> It(GetWorld()); It; ++It)
		{
			const FString Label = It->GetActorNameOrLabel();
			constexpr int32 PrefixLength = 13; // Factory_Rack_
			if (!Label.StartsWith(TEXT("Factory_Rack_")) || Label.Len() <= PrefixLength + 1 ||
				Label[PrefixLength + 1] != TCHAR('_')) continue;
			const int32 Row = Label[PrefixLength] - TCHAR('0');
			if (Row < 0 || Row >= WorkStationCount) continue;
			const FBox Bounds = It->GetComponentsBoundingBox();
			RackRows[Row] += Bounds;
			constexpr int32 BayStart = PrefixLength + 2;
			if (Bounds.IsValid && Label.Len() > BayStart + 2 &&
				FChar::IsDigit(Label[BayStart]) && FChar::IsDigit(Label[BayStart + 1]) &&
				Label.Mid(BayStart + 2).StartsWith(TEXT("_Deck")))
			{
				const int32 Bay = FCString::Atoi(*Label.Mid(BayStart, 2));
				if (Bay < BayCount) Decks[Row][Bay].Add(Bounds);
			}
		}

		for (int32 Row = 0; Row < WorkStationCount; ++Row)
		{
			int32 LabelCount = 0;
			for (int32 Bay = 0; Bay < BayCount; ++Bay)
			{
				TArray<FBox>& Tiers = Decks[Row][Bay];
				if (Tiers.Num() != TierCount) continue;
				Tiers.Sort([](const FBox& A, const FBox& B) { return A.Max.Z < B.Max.Z; });
				for (int32 Tier = 0; Tier < TierCount; ++Tier)
				{
					const FBox& Deck = Tiers[Tier];
					if (Tier == 0) RackBayDecks[Row][Bay] = Deck;
					else RackUpperDecks[Row][Bay][Tier - 1] = Deck;
					const FString SlotId = FString::Printf(TEXT("%c-%02d"), TCHAR('A' + Row), Tier * BayCount + Bay + 1);
					for (const float Side : {-1.f, 1.f})
					{
						UTextRenderComponent* Sign = NewObject<UTextRenderComponent>(this);
						AddInstanceComponent(Sign);
						Sign->SetAbsolute(true, true, true);
						Sign->SetHorizontalAlignment(EHTA_Center);
						Sign->SetVerticalAlignment(EVRTA_TextCenter);
						Sign->SetText(FText::FromString(SlotId));
						Sign->SetTextRenderColor(FColor::White);
						Sign->SetWorldSize(28.f);
						Sign->SetCollisionEnabled(ECollisionEnabled::NoCollision);
						const FVector Position(Side < 0.f ? Deck.Min.X - 8.f : Deck.Max.X + 8.f,
							Deck.GetCenter().Y, Deck.Max.Z + 48.f);
						Sign->SetWorldLocationAndRotation(Position, FRotator(0.f, Side < 0.f ? 180.f : 0.f, 0.f));
						Sign->RegisterComponent();
					}
					++LabelCount;
				}
			}
			if (RackRows[Row].IsValid)
				UE_LOG(LogTemp, Log, TEXT("Rack zone %c numbered slots: %d/%d"), TCHAR('A' + Row), LabelCount, BayCount * TierCount);
		}
	}
}

void AAutomatedForklift::ResolveWorkStations(const UForkliftSlamComponent& Slam, const FVector2D& Start)
{
	ScanRackRows();
	const float MapToWorldYaw = FMath::DegreesToRadians(GetActorRotation().Yaw) - Slam.GetPredictedYaw();
	const FVector WorldStart = GetActorLocation();
	for (int32 Index = 0; Index < WorkStationCount; ++Index)
	{
		const FBox& Row = RackRows[Index];
		if (IsWorkStationRegistered(Index) || !Row.IsValid) continue;
		const FVector Center = Row.GetCenter();
		const bool bAlongY = Row.GetSize().Y >= Row.GetSize().X;
		const FVector Along = bAlongY ? FVector::YAxisVector : FVector::XAxisVector;
		const FVector Across = bAlongY ? FVector::XAxisVector : FVector::YAxisVector;
		const float Edge = bAlongY ? Row.GetExtent().X : Row.GetExtent().Y;
		const float HalfLength = bAlongY ? Row.GetExtent().Y : Row.GetExtent().X;
		const float Radius = FMath::Max(GetNavigationHalfWidth() + 25.f, 100.f);
		double BestDistance = TNumericLimits<double>::Max();
		FVector BestPosition = FVector::ZeroVector, BestFacing = FVector::ZeroVector;
		for (const float Sign : {-1.f, 1.f})
		{
			for (const float Fraction : {0.f, -.25f, .25f, -.5f, .5f, -.75f, .75f})
			{
				FVector Candidate = Center + Across * Sign * (Edge + 260.f) + Along * (HalfLength * Fraction);
				Candidate.Z = WorldStart.Z;
				const double Distance = FVector::DistSquared2D(Candidate, WorldStart);
				if (Distance >= BestDistance || !IsFactoryAisleClear(Candidate, Radius)) continue;
				BestDistance = Distance;
				BestPosition = Candidate;
				BestFacing = -Across * Sign;
			}
		}
		if (BestFacing.IsNearlyZero()) continue;
		const FVector Offset = BestPosition - WorldStart;
		const FVector2D Goal = NavCentre(NavCell(Start + NavRotate(FVector2D(Offset.X, Offset.Y), -MapToWorldYaw)));
		const float Heading = FMath::DegreesToRadians(BestFacing.Rotation().Yaw) - MapToWorldYaw;
		WorkStations[Index] = {Goal, BestPosition, Heading, Slam.GetMapGeneration()};
		UpdateWorkStationSign(Index, BestPosition, BestFacing.Rotation());
		UE_LOG(LogTemp, Log, TEXT("Rack zone %c ready at %s"), TCHAR('A' + Index), *BestPosition.ToCompactString());
	}
}
bool AAutomatedForklift::HasFactoryRackRows() const
{
	if (!bRackRowsScanned) return false;
	for (const FBox& Row : RackRows)
		if (Row.IsValid) return true;
	return false;
}

float AAutomatedForklift::GetNavigationHeading(const UForkliftSlamComponent& Slam) const
{
	return bUsingFactoryOdometry
		? FMath::UnwindRadians(FMath::DegreesToRadians(GetActorRotation().Yaw) - FactoryMapToWorldYaw)
		: Slam.GetPredictedYaw();
}

bool AAutomatedForklift::PlanNavigationRoute(FVector2D Start)
{
	const auto* S = FindComponentByClass<UForkliftSlamComponent>();
	NavigationRoute.Reset();
	if (!S) return false;
	const bool bFactoryRoute = (FactoryServiceGoal.IsSet() || bFleetPickupGoal || bNavigationPickupTask) || ActiveWorkStation != INDEX_NONE || (!bNavigationGoalIsManual && HasFactoryRackRows());
	const FVector WorldStart = GetActorLocation();
	const float MapToWorldYaw = FMath::DegreesToRadians(GetActorRotation().Yaw) - GetNavigationHeading(*S);
	const float HalfWidth = GetNavigationHalfWidth();
	// Find the shortest route among aisles that leave room to steer with the
	// empty forks. A tight body-only margin led the pickup route along racks.
	const float Radius = FMath::Max(HalfWidth + (bNavigationPickupTask ? 100.f : 25.f), 100.f);
	if (ActiveWorkStation != INDEX_NONE && !bRackApproachPrestage)
	{
		const FVector WorldOffset = (ActiveRackSlot == INDEX_NONE ? WorkStations[ActiveWorkStation] : RackApproach).WorldPosition - WorldStart;
		NavigationGoal = Start + NavRotate(FVector2D(WorldOffset.X, WorldOffset.Y), -MapToWorldYaw);
	}

	if (FactoryServiceGoal.IsSet())
	{
		const FVector Offset = FactoryServiceGoal.GetValue() - WorldStart;
		NavigationGoal = Start + NavRotate(FVector2D(Offset.X, Offset.Y), -MapToWorldYaw);
	}
	TSet<FIntPoint> Blocked, Known;
	const int32 Padding = FMath::CeilToInt((HalfWidth + 25.f) / 40.f);
	if (!bFactoryRoute) for (const auto& Entry : S->GetCells())
	{
		const FIntPoint C = NavCell(FVector2D(Entry.Key.X+.5,Entry.Key.Y+.5)*S->CellCm);
		if (Entry.Value < 0) Known.Add(C);
		if (Entry.Value >= 3)
			for (int32 X=-Padding; X<=Padding; ++X)
				for (int32 Y=-Padding; Y<=Padding; ++Y)
					if (X*X+Y*Y<=Padding*Padding) Blocked.Add(C+FIntPoint(X,Y));
	}
	const FIntPoint Begin=NavCell(Start);
	FIntPoint End=NavCell(NavigationGoal);
	const double Now = GetWorld()->GetTimeSeconds();
	for (auto It = NavigationAvoidUntil.CreateIterator(); It; ++It)
	{
		if (It.Value() <= Now) It.RemoveCurrent();
		else if (It.Key() != Begin && It.Key() != End) Blocked.Add(It.Key());
	}
	TMap<FIntPoint, bool> CheckedAisles;
	const auto CanTraverse = [&](const FIntPoint& Cell)
	{
		if (Blocked.Contains(Cell)) return false;
		if (!bFactoryRoute) return Known.Contains(Cell);
		if (const bool* Cached = CheckedAisles.Find(Cell)) return *Cached;
		const FVector2D Offset = NavRotate(NavCentre(Cell) - Start, MapToWorldYaw);
		const bool bClear = IsFactoryAisleClear(WorldStart + FVector(Offset.X, Offset.Y, 0.f), Radius);
		CheckedAisles.Add(Cell, bClear);
		return bClear;
	};
	if (!CanTraverse(End) && bRackApproachPrestage && ActiveWorkStation != INDEX_NONE)
	{
		// The nominal prestage offset can land inside another rack's inflated
		// clearance even though the aisle alongside it is open. Move only this
		// intermediate goal; RackApproachFinalGoal remains the delivery goal.
		const FIntPoint RequestedEnd = End;
		float BestScore = BIG_NUMBER;
		for (int32 X = -6; X <= 6; ++X)
		for (int32 Y = -6; Y <= 6; ++Y)
		{
			const FIntPoint Candidate = RequestedEnd + FIntPoint(X, Y);
			if (!CanTraverse(Candidate)) continue;
			const float Score = FVector2D::Distance(NavCentre(Candidate), NavCentre(RequestedEnd)) +
				.05f * FVector2D::Distance(NavCentre(Candidate), Start);
			if (Score < BestScore) { BestScore = Score; End = Candidate; }
		}
		if (End != RequestedEnd)
		{
			NavigationGoal = NavCentre(End);
			UE_LOG(LogTemp, Warning, TEXT("[RACK_PRESTAGE] blocked waypoint moved %s -> %s radius=%.1fcm"),
				*RequestedEnd.ToString(), *End.ToString(), Radius);
		}
	}
	if (!CanTraverse(End) && FactoryServiceGoal.IsSet() && bServiceUnload)
	{
		// The pallet's exact floor-bay centre is a docking target, not a
		// traversable route endpoint with the loaded truck's full clearance.
		// Route to the closest open approach cell; docking handles the last metres.
		const FIntPoint RequestedEnd = End;
		float BestScore = BIG_NUMBER;
		for (int32 X = -12; X <= 12; ++X)
		for (int32 Y = -12; Y <= 12; ++Y)
		{
			const FIntPoint Candidate = RequestedEnd + FIntPoint(X, Y);
			if (FVector2D::Distance(NavCentre(Candidate), NavCentre(RequestedEnd)) > 580.f || !CanTraverse(Candidate)) continue;
			const float Score = FVector2D::Distance(NavCentre(Candidate), NavCentre(RequestedEnd)) +
				.05f * FVector2D::Distance(NavCentre(Candidate), Start);
			if (Score < BestScore) { BestScore = Score; End = Candidate; }
		}
		if (End != RequestedEnd)
		{
			NavigationGoal = NavCentre(End);
			UE_LOG(LogTemp, Warning, TEXT("[OUTBOUND_APPROACH] blocked bay route endpoint moved %s -> %s radius=%.1fcm"),
				*RequestedEnd.ToString(), *End.ToString(), Radius);
		}
	}
	if (!CanTraverse(End) && bNavigationPickupTask && bNavigationPickupPrestage)
	{
		const FIntPoint RequestedEnd = End;
		float BestScore = BIG_NUMBER;
		for (int32 X = -12; X <= 12; ++X)
		for (int32 Y = -12; Y <= 12; ++Y)
		{
			const FIntPoint Candidate = RequestedEnd + FIntPoint(X, Y);
			if (FVector2D::Distance(NavCentre(Candidate), NavCentre(RequestedEnd)) > 580.f || !CanTraverse(Candidate)) continue;
			const float Score = FVector2D::Distance(NavCentre(Candidate), NavCentre(RequestedEnd)) +
				.05f * FVector2D::Distance(NavCentre(Candidate), Start);
			if (Score < BestScore) { BestScore = Score; End = Candidate; }
		}
		if (End != RequestedEnd)
		{
			NavigationGoal = NavCentre(End);
			if (!bNavigationPickupTurnStage) NavigationPickupPrestageGoal = NavigationGoal;
			UE_LOG(LogTemp, Warning, TEXT("[PICKUP_APPROACH] blocked approach waypoint moved %s -> %s radius=%.1fcm"),
				*RequestedEnd.ToString(), *End.ToString(), Radius);
		}
	}
	if (Blocked.Contains(Begin) || !CanTraverse(End))
	{
		UE_LOG(LogTemp, Warning, TEXT("[NAV_ROUTE_FAIL] endpoint start=%s goal=%s blockedStart=%d clearGoal=%d radius=%.1f prestage=%d"),
			*Begin.ToString(), *End.ToString(), Blocked.Contains(Begin), CanTraverse(End), Radius, bRackApproachPrestage);
		return false;
	}
	TArray<FIntPoint> Open; Open.Add(Begin);
	TSet<FIntPoint> Closed;
	TMap<FIntPoint,float> Cost; Cost.Add(Begin,0.f);
	TMap<FIntPoint,FIntPoint> Parent;
	const FIntPoint Neighbours[] = {FIntPoint(1,0),FIntPoint(-1,0),FIntPoint(0,1),FIntPoint(0,-1), FIntPoint(1,1), FIntPoint(1,-1), FIntPoint(-1,1), FIntPoint(-1,-1)};
	for (int32 Iter=0; Iter<10000 && !Open.IsEmpty(); ++Iter)
	{
		int32 Best=0; float BestF=BIG_NUMBER;
		for (int32 I=0; I<Open.Num(); ++I)
		{
			const FIntPoint C=Open[I];
			const int32 DX = FMath::Abs(C.X - End.X), DY = FMath::Abs(C.Y - End.Y);
			// The rack-clearance penalty is a preference, not a reason to expand
			// the entire warehouse before moving towards a distant pickup.
			const float F = Cost[C] + 1.5f * (FMath::Max(DX, DY) + .41421356f * FMath::Min(DX, DY));
			if (F<BestF) { BestF=F; Best=I; }
		}
		const FIntPoint Current=Open[Best]; Open.RemoveAtSwap(Best);
		if (Current==End)
		{
			FIntPoint C=End;
			while (C!=Begin) { NavigationRoute.Insert(NavCentre(C),0); C=Parent[C]; }
			NavigationRoute.Add(NavigationGoal);
			if (bFactoryRoute && NavigationRoute.Num() > 2)
			{
				// Grid cells are 40 cm apart. Replace their stair-step turns
				// with the farthest straight segment whose full width stays clear.
				TArray<FVector2D> Smoothed;
				FVector2D From = Start;
				for (int32 Index = 0; Index < NavigationRoute.Num();)
				{
					int32 Furthest = Index;
					for (int32 Candidate = Index; Candidate < NavigationRoute.Num(); ++Candidate)
					{
						const FVector2D To = NavigationRoute[Candidate];
						const float Length = FVector2D::Distance(From, To);
						if (Length > 360.f) break;
						bool bClearSegment = true;
						for (float Travel = 40.f; Travel < Length; Travel += 40.f)
						{
							const FVector2D MapPoint = From + (To - From) * (Travel / Length);
							const FVector2D Offset = NavRotate(MapPoint - Start, MapToWorldYaw);
							const FVector SampleWorld = WorldStart + FVector(Offset.X, Offset.Y, 0.f);
						const bool bLoadedTransit = (bIsLoaded || bNavigationPickupTask) && FVector2D::Distance(MapPoint, NavigationGoal) > 500.f;
							if (!IsFactoryAisleClear(SampleWorld, Radius) ||
								(bLoadedTransit && !IsFactoryAisleClear(SampleWorld, Radius + 140.f)))
							{ bClearSegment = false; break; }
						}
						if (!bClearSegment) break;
						Furthest = Candidate;
					}
					Smoothed.Add(NavigationRoute[Furthest]);
					From = NavigationRoute[Furthest];
					Index = Furthest + 1;
				}
				NavigationRoute = MoveTemp(Smoothed);
			}
			return true;
		}
		Closed.Add(Current);
		for (FIntPoint D:Neighbours)
		{
			const FIntPoint Next=Current+D;
			if (Closed.Contains(Next) || !CanTraverse(Next)) continue;
			const bool bDiagonal = D.X != 0 && D.Y != 0;
			if (bDiagonal)
			{
				const FIntPoint SideX = Current + FIntPoint(D.X, 0);
				const FIntPoint SideY = Current + FIntPoint(0, D.Y);
				if (!CanTraverse(SideX) || !CanTraverse(SideY)) continue;
			}
			float RackProximityCost = 0.f;
			if (bNavigationPickupTask || bIsLoaded || CarriedPallet)
			{
				const FVector2D Offset = NavRotate(NavCentre(Next) - Start, MapToWorldYaw);
				const FVector2D WorldCell = FVector2D(WorldStart) + Offset;
				for (const FBox& Row : RackRows)
				{
					if (!Row.IsValid) continue;
					const double DX = FMath::Max3(Row.Min.X - WorldCell.X, 0.0, WorldCell.X - Row.Max.X);
					const double DY = FMath::Max3(Row.Min.Y - WorldCell.Y, 0.0, WorldCell.Y - Row.Max.Y);
					const double Clearance = FMath::Sqrt(DX * DX + DY * DY);
						RackProximityCost = FMath::Max(RackProximityCost, 1.f * FMath::Clamp((650.f - Clearance) / 650.f, 0.f, 1.f));
				}
				// Prefer the wide aisle while carrying a pallet. Actual collision
				// clearance remains the hard gate; this extra margin is route cost.
				if ((bIsLoaded || bNavigationPickupTask) &&
					FVector2D::Distance(NavCentre(Next), NavigationGoal) > 500.f &&
					!IsFactoryAisleClear(WorldStart + FVector(Offset.X, Offset.Y, 0.f), Radius + 140.f))
					RackProximityCost += 3.f;
			}
			const float G = Cost[Current] + (bDiagonal ? 1.41421356f : 1.f) + RackProximityCost;
			if (!Cost.Contains(Next)) { Open.Add(Next); Cost.Add(Next,G); Parent.Add(Next,Current); }
			else if (G<Cost[Next]) { Cost[Next]=G; Parent[Next]=Current; }
		}
	}
	UE_LOG(LogTemp, Warning, TEXT("[NAV_ROUTE_FAIL] disconnected start=%s goal=%s explored=%d checked=%d radius=%.1f prestage=%d"),
		*Begin.ToString(), *End.ToString(), Closed.Num(), CheckedAisles.Num(), Radius, bRackApproachPrestage);
	return false;
}

void AAutomatedForklift::UpdateNavigation(float Dt)
{
	const auto* TrackingSlam = FindComponentByClass<UForkliftSlamComponent>();
	const double FrameTime = GetWorld()->GetTimeSeconds();
	if (TrackingSlam && NavigationSensor && NavigationSensor->bScanEnabled && TrackingSlam->IsTrackingFresh(FrameTime) &&
		!(bNavigationActive && bUsingFactoryOdometry && (bNavigationPickupTask || (ActiveWorkStation != INDEX_NONE && bIsLoaded))))
	{
		FactoryPoseGeneration = TrackingSlam->GetMapGeneration();
		FactoryMapToWorldYaw = FMath::DegreesToRadians(GetActorRotation().Yaw) - TrackingSlam->GetPredictedYaw();
		const FVector2D Position(GetActorLocation().X, GetActorLocation().Y);
		FactoryMapOriginInWorld = Position - NavRotate(BodyPose(TrackingSlam, NavigationSensor), FactoryMapToWorldYaw);
	}
	if (!bNavigationActive)
	{
		const float Now = GetWorld()->GetTimeSeconds();
		if (PendingWorkStation != INDEX_NONE)
		{
			if (!FMath::IsNearlyZero(DriveInput) || !FMath::IsNearlyZero(SteerInput) ||
				!FMath::IsNearlyZero(LiftInput) || !FMath::IsNearlyZero(ReachInput) || !FMath::IsNearlyZero(SideShiftInput))
			{
				PendingWorkStation = INDEX_NONE;
				NavigationStatus = TEXT("구역 이동 대기 취소: 수동 조작");
			}
		}
		if (Now >= NextWorkStationSearch)
		{
			NextWorkStationSearch = Now + 1.f;
			const auto* Slam = FindComponentByClass<UForkliftSlamComponent>();
			if (NavigationSensor && NavigationSensor->bScanEnabled && Slam && Slam->IsTrackingFresh(Now))
			{
				const FVector2D Start = BodyPose(Slam, NavigationSensor);
				ResolveWorkStations(*Slam, Start);
				if (PendingWorkStation != INDEX_NONE && IsWorkStationRegistered(PendingWorkStation))
					GoToStation(PendingWorkStation, PendingRackSlot, true);
			}
		}
		return;
	}
	DriveInput=SteerInput=0.f;
	if (bNavigationPickupTask && (!NavigationPickupTarget.IsValid() || FVector::Dist2D(NavigationPickupTarget->GetActorLocation(), NavigationPickupTargetStart) > 10.f ||
		FMath::RadiansToDegrees(NavigationPickupTarget->GetActorQuat().AngularDistance(NavigationPickupTargetStartRotation)) > 5.f))
	{
		StopNavigation();
		NavigationStatus = TEXT("선택 파레트가 이동해 접근 계획을 중지했습니다");
		return;
	}
	const auto* S=FindComponentByClass<UForkliftSlamComponent>();
	const float Now=GetWorld()->GetTimeSeconds();
	if (S && bUsingFactoryOdometry && (bNavigationPickupTask || (ActiveWorkStation != INDEX_NONE && bIsLoaded)) &&
		NavigationMapGeneration != S->GetMapGeneration())
	{
		// The assigned pickup route is anchored to the simulator's world pose.
		// A SLAM reset invalidates its occupancy map, not that fixed transform.
		NavigationMapGeneration = S->GetMapGeneration();
		FactoryPoseGeneration = NavigationMapGeneration;
		NavigationRoute.Reset();
		NavigationReplanTime = 0.f;
		NavigationProgressTime = Now;
		UE_LOG(LogTemp, Warning, TEXT("[FACTORY_NAV] SLAM map reset; continuing fixed world transport route"));
	}
	if (S && NavigationMapGeneration != S->GetMapGeneration() && FactoryServiceGoal.IsSet())
	{
		const FVector Goal = FactoryServiceGoal.GetValue(); const bool Unload = bServiceUnload; StopNavigation(); GoToServicePoint(Goal, Unload); return;
	}
	if (S && NavigationMapGeneration != S->GetMapGeneration() && ActiveWorkStation != INDEX_NONE)
	{
		const int32 ResumeStation = ActiveWorkStation;
		const int32 ResumeSlot = ActiveRackSlot;
		StopNavigation();
		PendingWorkStation = ResumeStation;
		PendingRackSlot = ResumeSlot;
		NextWorkStationSearch = 0.f;
		NavigationStatus = FString::Printf(TEXT("%s 이동 대기: 지도 자동 복구 후 경로 재계산"), *WorkStationLabel(ResumeStation));
		return;
	}
	if (S && NavigationMapGeneration != S->GetMapGeneration() && !bNavigationGoalIsManual)
	{
		// SLAM may reset its map after several rejected scans. A patrol has no
		// fixed destination, so choose a new goal in the replacement map.
		NavigationMapGeneration = S->GetMapGeneration();
		bNavigationGoalSet = false;
		NavigationRoute.Reset();
		ExplorationVisited.Reset();
		ExplorationBlockedUntil.Reset();
		NavigationAvoidUntil.Reset();
		NavigationRecoveryStart = -1.f;
		NavigationRecoveryAttempts = 0;
		NavigationTrackingWaitStart = -1.f;
		NavigationProgressTime = Now;
		NavigationStatus = TEXT("자동 탐색: SLAM 지도 재설정 후 경로 다시 찾는 중");
		return;
	}
	if (!S || !NavigationSensor || !NavigationSensor->bScanEnabled || NavigationMapGeneration!=S->GetMapGeneration())
	{
		StopNavigation(); NavigationStatus=TEXT("중지: 센서 꺼짐 또는 지도 초기화"); return;
	}
	const bool bTrackingFresh = S->IsTrackingFresh(Now);
	const bool bFactoryNavigation = HasFactoryRackRows() && ((FactoryServiceGoal.IsSet() || bFleetPickupGoal || bNavigationPickupTask) || ActiveWorkStation != INDEX_NONE || !bNavigationGoalIsManual);
	// Explicit pallet approach requires centimetre-level staging accuracy.
	// In the factory simulation, anchor it to the simulator pose; the drifting
	// SLAM map otherwise reports arrival hundreds of centimetres early.
	const bool bUseFactoryOdometry = bAllowSimulatorPoseFallback && bFactoryNavigation && FactoryPoseGeneration == S->GetMapGeneration() &&
		(bNavigationPickupTask || (ActiveWorkStation != INDEX_NONE && bIsLoaded) || !bTrackingFresh);
	if (bUsingFactoryOdometry != bUseFactoryOdometry)
	{
		bUsingFactoryOdometry = bUseFactoryOdometry;
		NavigationReplanTime = 0.f;
		NavigationProgressTime = Now;
	}
	const bool bBridgingScan = !bTrackingFresh && !bUsingFactoryOdometry && NavigationRecoveryStart < 0.f && bNavigationGoalSet &&
		!NavigationRoute.IsEmpty() && S->CanBridgeRejectedScan(Now);
	const double ScanAge = Now - NavigationSensor->GetLatestScan().TimestampSeconds;
	const double ScanTimeout = NavigationSensor->GetScanTimeout();
	const bool bFrameSeverelyStalled = Dt > .5f;
	const bool bFrameSlow = Dt > .15f;
	if ((!bTrackingFresh && !bBridgingScan && !bUsingFactoryOdometry) || ScanAge > ScanTimeout || bFrameSeverelyStalled)
	{
		NavigationPickupLiftCommand = 0.f;
		if (bNavigationPickupLowering) NavigationPickupLowerProgressTime = Now;
		if (Dt > .15f)
			NavigationStatus = FString::Printf(TEXT("프레임 지연 대기 %.0fms (한도 150ms): 회복 시 자동 재개"), Dt * 1000.f);
		else if (NavigationSensor->GetLatestScan().TimestampSeconds <= 0.0)
			NavigationStatus = TEXT("시작 대기: LiDAR 첫 전체 스캔 수집 중");
		else if (ScanAge > ScanTimeout)
			NavigationStatus = FString::Printf(TEXT("정지: 라이다 스캔 지연 %.2fs (한도 %.2fs)"), ScanAge, ScanTimeout);
		else
			NavigationStatus = FString::Printf(TEXT("정지: SLAM 정합 대기 — %s"), *S->GetStatus());
		if (NavigationTrackingWaitStart < 0.f)
		{
			NavigationTrackingWaitStart = Now;
			UE_LOG(LogTemp, Warning, TEXT("Navigation hold: %s | load=%d lift=%.1f reach=%.1f"),
				*NavigationStatus, int32(CarriedPallet || bIsLoaded), LiftCm, ReachCm);
		}
		if (NavigationRecoveryStart >= 0.f && Now - NavigationRecoveryStart > 8.f)
		{
			StopNavigation();
			NavigationStatus=TEXT("복구 중지: 센서 또는 위치 추적 회복 실패 — SLAM 상태 확인 필요");
		}
		return;
	}
	if (bFrameSlow)
		NavigationStatus = FString::Printf(TEXT("저속 주행: 프레임 지연 %.0fms"), Dt * 1000.f);
	if (NavigationTrackingWaitStart>=0.f)
	{
		NavigationProgressTime=Now;
		if (bDockingModeActive) DockingProgressTime=Now;
		NavigationTrackingWaitStart=-1.f;
	}
	const bool bCarryingLoad = CarriedPallet || bIsLoaded;
	NavigationPickupLiftCommand = 0.f;
	if (bNavigationPickupTask && bNavigationPickupLowering)
	{
		// Keep the chassis stopped while preparing a safe travel height.  The
		// kinematic lift's normal obstacle sweeps remain active during lowering.
		if (bCarryingLoad || !SupportedLoadActors.IsEmpty() || ReachCm > 3.f ||
			!FMath::IsNearlyZero(LiftInput) || !FMath::IsNearlyZero(ReachInput) || !FMath::IsNearlyZero(SideShiftInput))
		{
			StopNavigation(); NavigationStatus = TEXT("자동 하강 중지: 적재물 또는 수동 조작 확인 필요"); return;
		}
		if (LiftCm <= 19.f)
		{
			bNavigationPickupLowering = false;
			NavigationProgressTime = Now;
			NavigationStatus = TEXT("주행 높이 준비 완료: 선택 파레트로 이동");
			UE_LOG(LogTemp, Warning, TEXT("[R16HD_NAV_LOWER] complete target=%s lift=%.2f"), *GetNameSafe(NavigationPickupTarget.Get()), LiftCm);
		}
		else
		{
			if (NavigationPickupLowerProgressLift - LiftCm >= .25f) { NavigationPickupLowerProgressLift = LiftCm; NavigationPickupLowerProgressTime = Now; }
			if (Now - NavigationPickupLowerProgressTime > 3.f)
			{
				UE_LOG(LogTemp, Warning, TEXT("[R16HD_NAV_LOWER] blocked target=%s lift=%.2f"), *GetNameSafe(NavigationPickupTarget.Get()), LiftCm);
				StopNavigation(); NavigationStatus = TEXT("자동 하강 중지: 포크 이동이 막혔습니다"); return;
			}
			NavigationPickupLiftCommand = -FMath::Min(.5f, (LiftCm - 18.f) / FMath::Max(1.f, Motion.UnloadedLowerSpeedCmPerSec * Dt));
			NavigationStatus = FString::Printf(TEXT("선택 대상 이동 전 포크 하강 %.1f / 18cm"), LiftCm);
			return;
		}
	}
	if (bCarryingLoad && !SupportedLoadActors.IsEmpty() && !bTransportHeightAdjusted && !IsSupportedLoadFullyInserted())
	{
		const int32 WaitingStation = ActiveWorkStation;
		const int32 WaitingSlot = ActiveRackSlot;
		StopNavigation();
		if (WaitingStation != INDEX_NONE) { PendingWorkStation = WaitingStation; PendingRackSlot = WaitingSlot; }
		NavigationStatus = TEXT("주행 대기: 포크를 팔레트 끝까지 넣은 뒤 운반 높이로 올리세요");
		return;
	}
	const bool bDeliveryHeightPrepared = ActiveWorkStation != INDEX_NONE && bTransportHeightAdjusted;
	const float TransportHeightLimit = bCarryingLoad || bDeliveryHeightPrepared ? 60.f : 20.f;
	if (LiftCm > TransportHeightLimit || (!bCarryingLoad && !bDeliveryHeightPrepared && ReachCm > 3.f) ||
		!FMath::IsNearlyZero(LiftInput) || !FMath::IsNearlyZero(ReachInput) || !FMath::IsNearlyZero(SideShiftInput))
	{
		StopNavigation();
		if (LiftCm > TransportHeightLimit)
			NavigationStatus = FString::Printf(TEXT("정지: 포크 %.1fcm → %.0fcm 이하로 낮추세요"), LiftCm, TransportHeightLimit);
		else if (!bCarryingLoad && ReachCm > 3.f)
			NavigationStatus = FString::Printf(TEXT("정지: 적재 미감지, 리치 %.1fcm → 3cm 이하로 접으세요"), ReachCm);
		else
			NavigationStatus = TEXT("정지: 포크 높이·리치·좌우 조작을 놓으세요");
		UE_LOG(LogTemp, Warning, TEXT("Navigation transport guard: %s"), *NavigationStatus);
		return;
	}
	const FVector2D WorldPosition(GetActorLocation().X, GetActorLocation().Y);
	if (FactoryServiceGoal.IsSet() && (!bCarryingLoad || bServiceUnload) && (bDockingModeActive || FVector::Dist2D(GetActorLocation(), FactoryServiceGoal.GetValue()) < 650.f))
	{
		bDockingModeActive = true;
		UpdateDockingRoute(Dt);
		return;
	}
	const FVector2D Pose = bUsingFactoryOdometry
		? NavRotate(WorldPosition - FactoryMapOriginInWorld, -FactoryMapToWorldYaw)
		: BodyPose(S, NavigationSensor);
	if (NavigationRecoveryStart >= 0.f)
	{
		const int32 FreshScans = S->GetScanCount() - NavigationRecoveryScan;
		if (Now - NavigationRecoveryStart < 1.f || FreshScans < 2)
		{
			NavigationStatus=FString::Printf(TEXT("복구 %d/10: 재스캔 %d/2 — %s"), NavigationRecoveryAttempts, FMath::Min(FreshScans, 2), *NavigationRecoveryReason);
			if (Now - NavigationRecoveryStart > 8.f)
			{
				StopNavigation(); NavigationStatus=TEXT("복구 중지: 새로운 LiDAR 스캔 시간 초과");
			}
			return;
		}
		NavigationRecoveryStart=-1.f;
		if (!PlanNavigationRoute(Pose))
		{
			if (!TryNavigationBackOut(TEXT("우회 경로 확보")))
				BeginNavigationRecovery(TEXT("목표로 연결되는 우회 경로 없음"));
			return;
		}
		NavigationReplanTime=Now+1.f;
		NavigationProgressPosition=Pose;
		NavigationProgressTime=Now;
		NavigationStatus=TEXT("재스캔 완료: 새 경로 주행 재개");
	}
	// The RGB-D insertion controller measures the remaining forward gap.  For
	// pickup staging, avoid chasing a single 15 cm circle with large steering
	// corrections when we are already on the pallet's approach centreline.
	const float StagingHeadingMap = FMath::UnwindRadians(NavigationPickupHeadingWorldRad - (FMath::DegreesToRadians(GetActorRotation().Yaw) - GetNavigationHeading(*S)));
	const FVector2D StagingError = NavRotate(NavigationGoal - Pose, -StagingHeadingMap);
	bool bOtherPalletBlocksPickupLane = false;
	if (bNavigationPickupTask && NavigationPickupTarget.IsValid())
	{
		const FVector TargetPosition = NavigationPickupTarget->GetActorLocation();
		const FVector ApproachAxis(FMath::Cos(NavigationPickupHeadingWorldRad), FMath::Sin(NavigationPickupHeadingWorldRad), 0.f);
		const FVector SideAxis(-ApproachAxis.Y, ApproachAxis.X, 0.f);
		const auto BlocksLane = [&](const AActor* Other)
		{
			if (!IsValid(Other) || Other == NavigationPickupTarget.Get()) return false;
			FVector Center, Extent;
			Other->GetActorBounds(true, Center, Extent);
			const FVector FromTarget = Center - TargetPosition;
			const float Lead = -FVector::DotProduct(FromTarget, ApproachAxis);
			const float Lateral = FMath::Abs(FVector::DotProduct(FromTarget, SideAxis));
			const float Ahead = FVector::DotProduct(Center - GetActorLocation(), ApproachAxis);
			return Lead > 150.f && Lead < 1600.f && Ahead > -200.f &&
				Lateral < GetNavigationHalfWidth() + FMath::Max(Extent.X, Extent.Y) + 40.f;
		};
		for (TActorIterator<APallet> It(GetWorld()); It && !bOtherPalletBlocksPickupLane; ++It)
			bOtherPalletBlocksPickupLane = BlocksLane(*It);
		for (TActorIterator<AWoodPallet> It(GetWorld()); It && !bOtherPalletBlocksPickupLane; ++It)
			bOtherPalletBlocksPickupLane = BlocksLane(*It);
	}
	const FVector2D RackWorldError = bCarryingLoad && ActiveRackSlot != INDEX_NONE
		? NavRotate(FVector2D(RackApproach.WorldPosition - GetActorLocation()), -RackApproach.Heading)
		: FVector2D::ZeroVector;
	const float RackHeadingError = bCarryingLoad && ActiveRackSlot != INDEX_NONE
		? FMath::Abs(FMath::UnwindRadians(RackApproach.Heading - FMath::DegreesToRadians(GetActorRotation().Yaw)))
		: BIG_NUMBER;
	const bool bLoadedRackArrival = bCarryingLoad && ActiveRackSlot != INDEX_NONE &&
		RackWorldError.X >= -15.f && RackWorldError.X <= 35.f &&
		FMath::Abs(RackWorldError.Y) <= 20.f && RackHeadingError <= FMath::DegreesToRadians(2.f);
	if (bCarryingLoad && ActiveRackSlot != INDEX_NONE && !bRackApproachPrestage && !bLoadedRackArrival &&
		FVector2D::Distance(Pose, NavigationGoal) < 500.f)
	{
		// Once the fork tips are close to the rack, do not keep advancing
		// diagonally past the insertion line. Back once to a usable approach
		// distance, then steer toward the centreline before the final 100 cm.
		if (!bRackAlignmentBacking && RackWorldError.X < 120.f &&
			(FMath::Abs(RackWorldError.Y) > 20.f || RackHeadingError > FMath::DegreesToRadians(5.f) || RackWorldError.X < -15.f))
			bRackAlignmentBacking = true;
		if (bRackAlignmentBacking)
		{
			// A fixed 280 cm reset leaves too little room to remove a large
			// lateral error, so the next forward arc repeats the same miss.
			const float AlignmentRunup = FMath::Clamp(220.f + 3.f * FMath::Abs(RackWorldError.Y), 280.f, 900.f);
			if (RackWorldError.X >= AlignmentRunup) bRackAlignmentBacking = false;
			else
			{
				FHitResult ReverseHit;
				if (!SweepForkliftBody(-GetActorForwardVector() * 20.f, TEXT("loaded rack alignment reverse"), ReverseHit, false))
				{
					DriveInput = -20.f / FMath::Max(1.f, Motion.ReverseSpeedCmPerSec);
					SteerInput = 0.f;
					NavigationStatus = FString::Printf(TEXT("선반 정렬 공간 확보: 뒤로 %.0fcm / 좌우 %.0fcm"),
						AlignmentRunup - RackWorldError.X, RackWorldError.Y);
						return;
				}
			}
		}
		const float DesiredYaw = FMath::RadiansToDegrees(RackApproach.Heading +
			FMath::Clamp(FMath::Atan2(RackWorldError.Y, FMath::Max(80.f, RackWorldError.X - 100.f)),
				-FMath::DegreesToRadians(30.f), FMath::DegreesToRadians(30.f)));
		const float TurnError = FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw, DesiredYaw);
		const float Speed = RackHeadingError > FMath::DegreesToRadians(10.f) ||
			FMath::Abs(RackWorldError.Y) > 30.f ? 30.f : RackWorldError.X > 200.f ? 45.f : 15.f;
		const float Wheelbase = FMath::Max(1.f, Dimensions.WheelbaseCm);
		const float MaxSteerAngle = FMath::Atan(Wheelbase / FMath::Max(1.f, Motion.AutoFrontTurningRadiusCm));
		const float MaxTurnRate = FMath::RadiansToDegrees(Speed / Wheelbase * FMath::Tan(MaxSteerAngle));
		const float TurnRate = FMath::Clamp(TurnError * 1.5f, -MaxTurnRate, MaxTurnRate);
		FHitResult ClearanceHit;
		if (RackWorldError.X > -15.f && !WouldForkRotationHitFixedObstacle(TurnRate * Dt) &&
			!SweepForkliftBody(GetActorForwardVector() * Speed, TEXT("loaded rack approach"), ClearanceHit, false))
		{
			if (Now - NavigationPickupDiagnosticTime >= 1.f)
			{
				NavigationPickupDiagnosticTime = Now;
				UE_LOG(LogTemp, Log, TEXT("[RACK_ALIGN] world=%s error=(%.1f,%.1f) yaw=%.1f desired=%.1f speed=%.1f steer=%.2f"),
					*GetActorLocation().ToString(), RackWorldError.X, RackWorldError.Y, GetActorRotation().Yaw,
					DesiredYaw, Speed, FMath::Clamp(FMath::Atan(FMath::DegreesToRadians(TurnRate) * Wheelbase / Speed) / MaxSteerAngle, -1.f, 1.f));
			}
			DriveInput = Speed / FMath::Max(1.f, Motion.ForwardSpeedCmPerSec);
			SteerInput = FMath::Clamp(FMath::Atan(FMath::DegreesToRadians(TurnRate) * Wheelbase / Speed) / MaxSteerAngle, -1.f, 1.f);
			NavigationStatus = FString::Printf(TEXT("선반 접근 중심선 정렬: 앞 %.0fcm / 좌우 %.0fcm / 방향 %.0f도"),
				RackWorldError.X, RackWorldError.Y, FMath::RadiansToDegrees(RackHeadingError));
			return;
		}
	}
	bool bPickupStagingCorridor = bNavigationPickupTask && !bNavigationPickupPrestage && StagingError.X >= -15.f && StagingError.X <= 35.f && FMath::Abs(StagingError.Y) <= 10.f;
	bool bPalletApproachWindow = false;
	if (bNavigationPickupTask && NavigationPickupTarget.IsValid())
	{
		const FVector PalletLocal = GetActorTransform().InverseTransformPosition(NavigationPickupTarget->GetActorLocation());
		const float HeadingError = FMath::Abs(FMath::UnwindRadians(NavigationPickupHeadingWorldRad - FMath::DegreesToRadians(GetActorRotation().Yaw)));
		bPalletApproachWindow = PalletLocal.X >= 340.f && PalletLocal.X <= 410.f &&
			FMath::Abs(StagingError.Y) <= 8.f && HeadingError <= FMath::DegreesToRadians(3.f);
		if (!bNavigationPickupPrestage) bPickupStagingCorridor |= bPalletApproachWindow;
	}
	const bool bPickupTurnCorridor = bNavigationPickupTurnStage && FVector2D::Distance(Pose, NavigationGoal) <= 100.f;
	if (bNavigationPickupTask && !bNavigationPickupPrestage && NavigationPickupTarget.IsValid() &&
		FVector2D::Distance(Pose, NavigationGoal) < 120.f &&
		FMath::Abs(FMath::UnwindRadians(NavigationPickupHeadingWorldRad - FMath::DegreesToRadians(GetActorRotation().Yaw))) > FMath::DegreesToRadians(20.f))
	{
		// A vehicle can reach the staging point facing away from the pallet.
		// Chasing that same point cannot correct a large heading error and makes
		// it circle until the progress watchdog fires. Plan a run-up on the
		// insertion axis and keep the normal collision-checked planner active.
		const FVector Axis(FMath::Cos(NavigationPickupHeadingWorldRad), FMath::Sin(NavigationPickupHeadingWorldRad), 0.f);
		const FVector Runup = NavigationPickupTarget->GetActorLocation() - Axis * 800.f;
		const FVector Delta = Runup - GetActorLocation();
		const float MapYaw = FMath::DegreesToRadians(GetActorRotation().Yaw) - GetNavigationHeading(*S);
		NavigationPickupPrestageGoal = Pose + NavRotate(FVector2D(Delta.X, Delta.Y), -MapYaw);
		NavigationGoal = NavigationPickupPrestageGoal;
		bNavigationPickupPrestage = true;
		NavigationRoute.Reset(); NavigationReplanTime = 0.f; NavigationProgressTime = Now;
		NavigationStatus = TEXT("접근 방향 재정렬: 안전한 직선 접근 위치로 이동");
		UE_LOG(LogTemp, Warning, TEXT("[PICKUP_HEADING_RUNUP] vehicle=%d target=%s headingError=%.1f runup=%s"), FleetId + 1,
			*GetNameSafe(NavigationPickupTarget.Get()), FMath::RadiansToDegrees(FMath::UnwindRadians(NavigationPickupHeadingWorldRad - FMath::DegreesToRadians(GetActorRotation().Yaw))), *Runup.ToString());
		return;
	}
	const bool bPickupPrestageCorridor = bNavigationPickupPrestage && !bNavigationPickupTurnStage && StagingError.X >= -650.f &&
		StagingError.X <= 250.f && FMath::Abs(StagingError.Y) <= 25.f &&
		FMath::Abs(FMath::UnwindRadians(NavigationPickupHeadingWorldRad - FMath::DegreesToRadians(GetActorRotation().Yaw))) <= FMath::DegreesToRadians(5.f);
	if (bNavigationPickupTask && bNavigationPickupPrestage && !bNavigationPickupTurnStage &&
		!bOtherPalletBlocksPickupLane &&
		!bPickupPrestageCorridor && StagingError.X > -500.f && NavigationPickupTarget.IsValid() &&
		FVector2D::Distance(Pose, NavigationGoal) < 900.f && FMath::Abs(StagingError.Y) < 180.f)
	{
		const FVector2D ApproachAxis(FMath::Cos(NavigationPickupHeadingWorldRad), FMath::Sin(NavigationPickupHeadingWorldRad));
		// Track a point ahead on the insertion line. A fixed point at the
		// rack lets a diagonal approach converge only when turning room is gone.
		const FVector2D SideAxis(-ApproachAxis.Y, ApproachAxis.X);
		const FVector2D ToPallet = FVector2D(NavigationPickupTarget->GetActorLocation() - GetActorLocation());
		const float CrossTrack = FVector2D::DotProduct(ToPallet, SideAxis);
		const FVector2D ToGoal = ApproachAxis * 140.f + SideAxis * CrossTrack;
		const float TurnError = FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw,
			FMath::RadiansToDegrees(FMath::Atan2(ToGoal.Y, ToGoal.X)));
		const float Speed = 30.f;
		const float Wheelbase = FMath::Max(1.f, Dimensions.WheelbaseCm);
		const float MaxSteerAngle = FMath::Atan(Wheelbase / FMath::Max(1.f, Motion.AutoFrontTurningRadiusCm));
		const float MaxTurnRate = FMath::RadiansToDegrees(Speed / Wheelbase * FMath::Tan(MaxSteerAngle));
		const float TurnRate = FMath::Clamp(FMath::RadiansToDegrees(
			2.f * Speed * FMath::Sin(FMath::DegreesToRadians(TurnError)) / ToGoal.Size()), -MaxTurnRate, MaxTurnRate);
		FHitResult ClearanceHit;
		// This shortcut only makes sense while roughly facing the aisle. When
		// facing away, the collision-checked planner must find a reversing arc.
		if (FMath::Abs(TurnError) < 75.f && !WouldForkRotationHitFixedObstacle(TurnRate * Dt) &&
			!SweepForkliftBody(GetActorForwardVector() * Speed, TEXT("pickup aisle alignment"), ClearanceHit, false))
		{
			DriveInput = Speed / FMath::Max(1.f, Motion.ForwardSpeedCmPerSec);
			SteerInput = FMath::Clamp(FMath::Atan(FMath::DegreesToRadians(TurnRate) * Wheelbase / Speed) / MaxSteerAngle, -1.f, 1.f);
			NavigationStatus = FString::Printf(TEXT("입고장 통로 중심선 정렬: 좌우 %.0fcm"), StagingError.Y);
			return;
		}
	}
	if (bNavigationPickupTask && !bNavigationPickupPrestage && !bPickupStagingCorridor &&
		!bOtherPalletBlocksPickupLane &&
		NavigationPickupTarget.IsValid() && FVector2D::Distance(Pose, NavigationGoal) < 800.f &&
		FMath::Abs(StagingError.Y) < 200.f)
	{
		const FVector PalletLocal = GetActorTransform().InverseTransformPosition(NavigationPickupTarget->GetActorLocation());
		if (PalletLocal.X > 260.f && PalletLocal.X < 1300.f)
		{
			const float AxisYaw = FMath::RadiansToDegrees(NavigationPickupHeadingWorldRad);
			const float CrossTrackCorrection = FMath::RadiansToDegrees(FMath::Atan2(StagingError.Y, 140.f));
			const float TurnError = FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw, AxisYaw + CrossTrackCorrection);
			const float HeadingErrorDeg = FMath::Abs(FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw,
				FMath::RadiansToDegrees(NavigationPickupHeadingWorldRad)));
			if (PalletLocal.X < 450.f &&
				(FMath::Abs(StagingError.Y) > 35.f || HeadingErrorDeg > 12.f))
			{
				const FVector Axis(FMath::Cos(NavigationPickupHeadingWorldRad), FMath::Sin(NavigationPickupHeadingWorldRad), 0.f);
				// Back up only far enough for the current heading and lateral error.
				// The old fixed 1100 cm run-up sent a nearly arrived truck on a full loop.
				const float TurnRoom = 2.f * Motion.AutoFrontTurningRadiusCm *
					FMath::Sin(FMath::DegreesToRadians(FMath::Min(HeadingErrorDeg, 90.f)));
				const float RunupDistance = FMath::Clamp(400.f + FMath::Max3(180.f, TurnRoom,
					static_cast<float>(2.f * FMath::Abs(StagingError.Y))), 580.f, 800.f);
				const FVector Runup = NavigationPickupTarget->GetActorLocation() - Axis * RunupDistance;
				const FVector Delta = Runup - GetActorLocation();
				const float MapYaw = FMath::DegreesToRadians(GetActorRotation().Yaw) - GetNavigationHeading(*S);
				NavigationPickupPrestageGoal = Pose + NavRotate(FVector2D(Delta.X, Delta.Y), -MapYaw);
				NavigationGoal = NavigationPickupPrestageGoal;
				bNavigationPickupPrestage = true;
				NavigationRoute.Reset();
				NavigationReplanTime = 0.f;
				NavigationProgressTime = Now;
				UE_LOG(LogTemp, Log, TEXT("[PICKUP_REALIGN] target=%s heading=%.1f lateral=%.1f runup=%.0fcm"),
					*GetNameSafe(NavigationPickupTarget.Get()), HeadingErrorDeg, StagingError.Y, RunupDistance);
				NavigationStatus = TEXT("팔레트 정면 정렬: 필요한 회전 공간으로 재접근");
				return;
			}
			FHitResult ClearanceHit;
			const float ApproachSpeed = HeadingErrorDeg > 15.f ? 30.f :
				HeadingErrorDeg > 8.f || FMath::Abs(StagingError.Y) > 40.f ? 20.f :
				PalletLocal.X > 550.f ? 45.f : PalletLocal.X > 410.f ? 25.f : 15.f;
			const float Wheelbase = FMath::Max(1.f, Dimensions.WheelbaseCm);
			const float MaxSteerAngle = FMath::Atan(Wheelbase / FMath::Max(1.f, Motion.AutoFrontTurningRadiusCm));
			const float MaxTurnRate = FMath::RadiansToDegrees(ApproachSpeed / Wheelbase * FMath::Tan(MaxSteerAngle));
			const float TurnRate = FMath::Clamp(TurnError * 1.5f, -MaxTurnRate, MaxTurnRate);
			const float RequestedSteer = FMath::Clamp(FMath::Atan(FMath::DegreesToRadians(TurnRate) * Wheelbase /
				ApproachSpeed) / MaxSteerAngle, -1.f, 1.f);
			if (!WouldForkRotationHitFixedObstacle(TurnRate * Dt) &&
				!SweepForkliftBody(GetActorForwardVector() * ApproachSpeed, TEXT("pickup final approach"), ClearanceHit, false))
			{
				DriveInput = ApproachSpeed / FMath::Max(1.f, Motion.ForwardSpeedCmPerSec);
				SteerInput = RequestedSteer;
				NavigationStatus = FString::Printf(TEXT("파레트 중심선 접근: 좌우 %.0fcm / 방향 %.0f도"), StagingError.Y,
					FMath::RadiansToDegrees(FMath::UnwindRadians(NavigationPickupHeadingWorldRad - FMath::DegreesToRadians(GetActorRotation().Yaw))));
				return;
			}
		}
	}
	if (bNavigationPickupTask && !bNavigationPickupPrestage && !bPickupStagingCorridor &&
		!bOtherPalletBlocksPickupLane &&
		NavigationPickupTarget.IsValid() && FVector2D::Distance(Pose, NavigationGoal) < 120.f)
	{
		const float HeadingError = FMath::UnwindRadians(NavigationPickupHeadingWorldRad - FMath::DegreesToRadians(GetActorRotation().Yaw));
		const FVector PalletLocal = GetActorTransform().InverseTransformPosition(NavigationPickupTarget->GetActorLocation());
		if (FMath::Abs(HeadingError) > FMath::DegreesToRadians(8.f) &&
			FMath::Abs(HeadingError) < FMath::DegreesToRadians(60.f) &&
			FMath::Abs(StagingError.Y) < 100.f && PalletLocal.X > 300.f && PalletLocal.X < 550.f)
		{
			FHitResult ClearanceHit;
			if (!WouldForkRotationHitFixedObstacle(FMath::Sign(HeadingError) * 10.f * Dt) &&
				!SweepForkliftBody(GetActorForwardVector() * 30.f, TEXT("pickup staging alignment"), ClearanceHit, false))
			{
				DriveInput = 30.f / FMath::Max(1.f, Motion.ForwardSpeedCmPerSec);
				SteerInput = FMath::Sign(HeadingError);
				NavigationStatus = FString::Printf(TEXT("파레트 정면 접근: 방향 %.1f도 보정 중"), FMath::RadiansToDegrees(HeadingError));
				return;
			}
		}
	}
	if (bNavigationGoalSet && (bPickupTurnCorridor || bPickupPrestageCorridor || bPickupStagingCorridor ||
		(bRackApproachPrestage && FVector2D::Distance(Pose, NavigationGoal) < 120.f) ||
		(!bNavigationPickupTask && (FactoryServiceGoal.IsSet() ? FVector::Dist2D(GetActorLocation(), FactoryServiceGoal.GetValue()) < 1.5f : (bCarryingLoad && ActiveRackSlot != INDEX_NONE ? bLoadedRackArrival : FVector2D::Distance(Pose,NavigationGoal) < 70.f)))))
	{
		if (bRackApproachPrestage)
		{
			UE_LOG(LogTemp, Warning, TEXT("[RACK_PRESTAGE] exit world=%s yaw=%.1f final=%s"),
				*GetActorLocation().ToString(), GetActorRotation().Yaw, *RackApproach.WorldPosition.ToString());
			if (!bRackApproachCenterlineStage)
			{
				// The broad aisle waypoint is lateral to the bay. Reach the
				// approach centreline before asking the truck to face the rack.
				const FVector ApproachForward(FMath::Cos(RackApproach.Heading), FMath::Sin(RackApproach.Heading), 0.f);
				const FVector CenterlineWorld = RackApproach.WorldPosition - ApproachForward * 600.f;
				const FVector Delta = CenterlineWorld - GetActorLocation();
				const float MapToWorldYaw = FMath::DegreesToRadians(GetActorRotation().Yaw) - GetNavigationHeading(*S);
				NavigationGoal = Pose + NavRotate(FVector2D(Delta.X, Delta.Y), -MapToWorldYaw);
				bRackApproachCenterlineStage = true;
				NavigationStatus = TEXT("선반 정면 통로로 이동");
			}
			else
			{
				UE_LOG(LogTemp, Warning, TEXT("[RACK_CENTERLINE] reached waypoint; continue to measured rack alignment: world=%s yawError=%.1fdeg distance=%.1fcm"),
					*GetActorLocation().ToString(), FMath::RadiansToDegrees(RackHeadingError), FVector2D::Distance(Pose, NavigationGoal));
				bRackApproachPrestage = false;
				bRackApproachCenterlineStage = false;
				NavigationGoal = RackApproachFinalGoal;
				NavigationStatus = TEXT("선반 중심선에서 직선 접근");
			}
			NavigationRoute.Reset();
			NavigationReplanTime = 0.f;
			NavigationProgressTime = Now;
			return;
		}
		if (bNavigationPickupTurnStage)
		{
			bNavigationPickupTurnStage = false;
			NavigationGoal = NavigationPickupPrestageGoal;
			NavigationRoute.Reset();
			NavigationReplanTime = 0.f;
			NavigationProgressTime = Now;
			NavigationStatus = TEXT("입고장 접근 통로 진입: 미리 회전하여 정면으로 접근");
			return;
		}
		if (bNavigationPickupPrestage)
		{
			bNavigationPickupPrestage = false;
			NavigationGoal = NavigationPickupFinalGoal;
			NavigationRoute.Reset();
			NavigationReplanTime = 0.f;
			NavigationProgressTime = Now;
			NavigationStatus = TEXT("파레트 정면 준비 완료: 삽입 위치로 직진");
			return;
		}
		if (bNavigationGoalIsManual)
		{
			if (bNavigationPickupTask && NavigationPickupTarget.IsValid())
			{
				AActor* PickupTarget = NavigationPickupTarget.Get();
				const auto* PickupController = Cast<AForkliftPlayerController>(GetController());
				if (MonitorPickupTarget.Get() != PickupTarget && (!PickupController || PickupController->GetSelectedWorkTarget() != PickupTarget))
				{ StopNavigation(); NavigationStatus = TEXT("선택 대상이 바뀌어 자동 집기를 중지했습니다"); return; }
				const float HeadingError = FMath::UnwindRadians(NavigationPickupHeadingWorldRad - FMath::DegreesToRadians(GetActorRotation().Yaw));
				if (FMath::Abs(HeadingError) > FMath::DegreesToRadians(3.f))
				{
					if (bBridgingScan) { NavigationStatus = TEXT("파레트 정면 정렬 대기: LiDAR 위치 확인 중"); return; }
					const float TurnRate = FMath::Clamp(FMath::RadiansToDegrees(HeadingError) * 2.f, -15.f, 15.f);
					if (WouldForkRotationHitFixedObstacle(TurnRate * Dt))
					{ StopNavigation(); NavigationStatus = TEXT("파레트 정면 정렬 중지: 회전 경로에 장애물"); return; }
					const FVector PalletLocal = GetActorTransform().InverseTransformPosition(PickupTarget->GetActorLocation());
					const bool bBackAwayToAlign = PalletLocal.X > 0.f && PalletLocal.X < 500.f && FMath::Abs(HeadingError) > FMath::DegreesToRadians(8.f);
					// A rolling steering correction must leave room for the fork tips;
					// Back away while turning if the pallet is already close.
					const float Speed = bBackAwayToAlign ? -12.f : 8.f;
					const float Wheelbase = FMath::Max(1.f, Dimensions.WheelbaseCm);
					const float MaxSteer = FMath::Atan(Wheelbase / FMath::Max(1.f, Motion.AutoFrontTurningRadiusCm));
					SteerInput = FMath::Clamp(FMath::Atan(FMath::DegreesToRadians(TurnRate) * Wheelbase / Speed) / MaxSteer, -1.f, 1.f);
					DriveInput = bBackAwayToAlign ? -12.f / FMath::Max(1.f, Motion.ReverseSpeedCmPerSec)
						: 8.f / FMath::Max(1.f, Motion.ForwardSpeedCmPerSec);
					NavigationStatus = FString::Printf(TEXT("선택 파레트 정면 정렬 %.1f도 (%s)"), FMath::RadiansToDegrees(HeadingError), bBackAwayToAlign ? TEXT("후진") : TEXT("전진"));
					return;
				}
				UE_LOG(LogTemp, Warning, TEXT("[R16HD_TARGET_NAV] arrived target=%s headingError=%.2f mapGoalError=%.2f stagingForward=%.2f stagingLateral=%.2f world=%s; starting RGB-D pickup"), *GetNameSafe(PickupTarget), FMath::RadiansToDegrees(HeadingError), FVector2D::Distance(Pose,NavigationGoal), StagingError.X, StagingError.Y, *GetActorLocation().ToString());
				StopNavigation();
				ToggleAutoPickup();
				NavigationStatus = TEXT("선택 파레트 정면 도착: RGB-D 구멍 탐색 시작");
				return;
			}
			const int32 ArrivedStation = ActiveWorkStation;
			if (FactoryServiceHeading.IsSet() && FMath::Abs(FMath::FindDeltaAngleDegrees(GetActorRotation().Yaw, FactoryServiceHeading.GetValue())) > (TransportCoordinator ? TransportCoordinator->ContactYawToleranceDeg : 3.f)) goto FollowNavigationRoute;
			const int32 ArrivedRackSlot = ActiveRackSlot;
			if (bFleetPickupGoal && FMath::Abs(FMath::UnwindRadians(
				FleetPickupHeadingWorldRadians - FMath::DegreesToRadians(GetActorRotation().Yaw))) > FMath::DegreesToRadians(5.f))
				goto FollowNavigationRoute;
			if (ArrivedStation != INDEX_NONE)
			{
				const float HeadingError = FMath::UnwindRadians(ActiveRackSlot == INDEX_NONE ? WorkStations[ArrivedStation].Heading - GetNavigationHeading(*S) : RackApproach.Heading - FMath::DegreesToRadians(GetActorRotation().Yaw));
				const float HeadingTolerance = ActiveRackSlot == INDEX_NONE ? 5.f : 2.f;
				if (FMath::Abs(HeadingError) > FMath::DegreesToRadians(HeadingTolerance)) goto FollowNavigationRoute;
			}
			StopNavigation();
			if (ActiveRackSlot != INDEX_NONE && ArrivedStation != INDEX_NONE)
			{
				NavigationStatus = FString::Printf(TEXT("%c-%02d 선반 앞 도착"), TCHAR('A' + ArrivedStation), ActiveRackSlot + 1);
				const int32 Tier = ActiveRackSlot / RackBayCount;
				const int32 Bay = ActiveRackSlot % RackBayCount;
				const TOptional<FBox>& Deck = Tier == 0 ? RackBayDecks[ArrivedStation][Bay] : RackUpperDecks[ArrivedStation][Bay][Tier - 1];
				if (bCarryingLoad && Deck.IsSet()) BeginRackDrop(Deck.GetValue());
				else if (Tier > 0)
				{
					RackHeightTarget = RackUpperDecks[ArrivedStation][ActiveRackSlot % RackBayCount][Tier - 1];
					RackHeightStarted = GetWorld()->GetTimeSeconds();
					RackHeightFrame = SensorFrameId;
					RackHeightStableFrames = 0;
					NavigationStatus = RackHeightTarget.IsSet() ? TEXT("선택한 층의 팔레트 삽입구 확인 중") : TEXT("선택한 층의 선반 위치를 찾지 못했습니다");
				}
			}
			else if (bCarryingLoad && !SupportedLoadActors.IsEmpty()) BeginTransportUnload(ArrivedStation);
			else NavigationStatus = ArrivedStation != INDEX_NONE ? FString::Printf(TEXT("%s 선반 앞 도착"), *WorkStationLabel(ArrivedStation)) : TEXT("지정한 목표 위치에 도착했습니다");
			if (ArrivedRackSlot != INDEX_NONE)
			{
				if (AForkliftFleetManager* Manager = FleetManager.Get())
					Manager->NotifyStationArrival(this, ArrivedStation, ArrivedRackSlot);
			}
			return;
		}
		ExplorationVisited.Add(NavigationGoal);
		if (ExplorationVisited.Num()>6) ExplorationVisited.RemoveAt(0);
		bNavigationGoalSet=false;
		ExplorationBlockedGoals=0;
	}
	if (FVector2D::Distance(Pose,NavigationProgressPosition)>15.f)
	{
		NavigationProgressPosition=Pose; NavigationProgressTime=Now;
		NavigationRecoveryAttempts=0;
	}
	if (bNavigationGoalSet && Now-NavigationProgressTime >
		(FactoryServiceGoal.IsSet() && FVector::Dist2D(GetActorLocation(), FactoryServiceGoal.GetValue()) < 100.f ? 45.f :
		(bNavigationPickupTask && FVector2D::Distance(Pose, NavigationGoal) < 500.f ? 30.f : 12.f)))
	{
		if (!TryNavigationBackOut(TEXT("12초간 이동 진행 없음"))) BeginNavigationRecovery(TEXT("12초간 이동 진행 없음"));
		return;
	}
	if (!bNavigationGoalSet)
	{
		if (!SelectExplorationGoal(Pose))
		{
			StopNavigation(); NavigationStatus=TEXT("순찰 정지: 현재 폭으로 연결된 안전 통로를 찾지 못했습니다"); return;
		}
	}
	else if (!bBridgingScan && Now>=NavigationReplanTime)
	{
		NavigationReplanTime=Now+1.f;
		if (!PlanNavigationRoute(Pose))
		{
			if (bNavigationGoalIsManual)
			{
				if (!TryNavigationBackOut(TEXT("목표 통로가 막힘")))
					BeginNavigationRecovery(TEXT("목표 통로가 막힘"));
				return;
			}
			ExplorationBlockedUntil.Add(NavCell(NavigationGoal),Now+30.0);
			bNavigationGoalSet=false;
			NavigationStatus=TEXT("경로 변경: 다른 탐색 지점 선택 중");
			return;
		}
	}
FollowNavigationRoute:
	while (NavigationRoute.Num()>1 && FVector2D::Distance(Pose,NavigationRoute[0])<70.f) NavigationRoute.RemoveAt(0);
	if (NavigationRoute.IsEmpty()) return;
	// SLAM map yaw is relative to the scan/map origin. Actor yaw is an absolute
	// world angle and can have a different zero, so use the SLAM heading to
	// rotate a map-frame route point into the vehicle's local scan frame.
	FVector2D LookAhead=NavigationRoute[0];
    // Look farther down a clear straight aisle so the speed planner can
    // choose cruise speed without repeatedly braking for nearby grid cells.
    for (int32 I=1; I<NavigationRoute.Num(); ++I)
    {
        if (I>1 && FVector2D::DotProduct((NavigationRoute[I]-NavigationRoute[I-1]).GetSafeNormal(),
            (NavigationRoute[I-1]-NavigationRoute[I-2]).GetSafeNormal())<.95) break;
        LookAhead=NavigationRoute[I];
        if (FVector2D::Distance(Pose,LookAhead)>=(FactoryServiceGoal.IsSet() ? 400.f : 350.f)) break;
    }
    const float HeadingNow = bUsingFactoryOdometry
		? FMath::UnwindRadians(FMath::DegreesToRadians(GetActorRotation().Yaw) - FactoryMapToWorldYaw)
		: GetNavigationHeading(*S);
    if (FactoryServiceGoal.IsSet() && FVector2D::Distance(Pose, NavigationGoal) < 200.f) LookAhead = NavigationGoal;
	if (ActiveRackSlot != INDEX_NONE && FVector2D::Distance(Pose, NavigationGoal) < 150.f) LookAhead = NavigationGoal;
    FVector2D Target=NavRotate(LookAhead-Pose,-HeadingNow);
    if (FactoryServiceGoal.IsSet() && FVector::Dist2D(GetActorLocation(), FactoryServiceGoal.GetValue()) < 800.f)
    {
        // Final docking uses station-relative simulator feedback, not drifting SLAM.
        // A physical vehicle would obtain this feedback from its docking sensors.
        const FVector DockDelta = FactoryServiceGoal.GetValue() - GetActorLocation();
        Target = NavRotate(FVector2D(DockDelta.X, DockDelta.Y), -FMath::DegreesToRadians(GetActorRotation().Yaw));
    }
	TArray<UBoxComponent*> Parts = {BodyCollision, LeftSupportLegCollision, RightSupportLegCollision,
		LeftForkCollision, RightForkCollision, LidarMastOccluder};
	GetSupportedPalletShapes(Parts);

	struct FLocalPart
	{
		FTransform Frame;
		FVector Extent;
	};
	TArray<FLocalPart, TInlineAllocator<16>> LocalParts;
	FBox Bounds(ForceInit);
	for (const UBoxComponent* Part : Parts)
	{
		FTransform Frame = Part->GetComponentTransform().GetRelativeTransform(GetActorTransform());
		Frame.SetScale3D(FVector::OneVector);
		const FVector Extent = Part->GetScaledBoxExtent();
		LocalParts.Add({Frame, Extent});
		Bounds += FBox(-Extent, Extent).TransformBy(Frame);
	}

	struct FLocalObstacle
	{
		FVector Position;
		double RequiredClearance;
	};
	const auto ClearanceFromParts = [&LocalParts](const FVector& Point)
	{
		double Clearance = TNumericLimits<double>::Max();
		for (const FLocalPart& Part : LocalParts)
		{
			const FVector Local = Part.Frame.InverseTransformPositionNoScale(Point);
			const FVector Delta = Local.GetAbs() - Part.Extent;
			Clearance = FMath::Min(Clearance, Delta.GetMax());
		}
		return Clearance;
	};
	TArray<FLocalObstacle> Obstacles;
	int32 SelectedTargetReturns = 0;
	const auto& Scan = NavigationSensor->GetLatestScan();
	const FBox Nearby = Bounds.ExpandBy(175.0);
	for (const auto& Ray : Scan.Samples)
	{
		if (!Ray.bValid || Ray.ReturnKind != ELidarReturnKind::ExternalHit) continue;
		const FVector BodyPoint = Scan.SensorToBody.TransformPosition(Ray.LocalPointCm);
		if (BodyPoint.Z <= NavigationSensor->GetGroundHeightInBody() + 6.f) continue;
		const FVector2D MapPoint = S->GetPosition() + NavRotate(FVector2D(Ray.LocalPointCm.X, Ray.LocalPointCm.Y), S->GetYaw());
		const FVector2D XY = bUsingFactoryOdometry ? FVector2D(BodyPoint.X, BodyPoint.Y) : NavRotate(MapPoint - Pose, -HeadingNow);
		const FVector Point(XY.X, XY.Y, BodyPoint.Z);
		if (!Nearby.IsInsideOrOn(Point)) continue;
		if (bNavigationPickupTask && Ray.HitActor.Get() == NavigationPickupTarget.Get()) ++SelectedTargetReturns;
		Obstacles.Add({Point, FMath::Clamp(ClearanceFromParts(Point), 0.0, 15.0)});
	}
	const float DockRemainingCm = FactoryServiceGoal.IsSet() ? FVector::Dist2D(GetActorLocation(), FactoryServiceGoal.GetValue()) : BIG_NUMBER;
	const float ChargeCruise = FactoryServiceGoal.IsSet() && TransportCoordinator && !bBridgingScan && S->GetConfidence() >= .65f ?
		FMath::Clamp(TransportCoordinator->ChargingReturnCruiseCmPerSec, 30.f, Motion.ForwardSpeedCmPerSec) : 0.f;
	float Best=-BIG_NUMBER, BestSpeed=0.f, BestRate=0.f;
	// Normal route travel must approach the pallet fork-first. Reverse is
	// reserved for the separate, collision-checked recovery manoeuvre.
	const float CruiseSpeed = !bBridgingScan && S->GetConfidence() >= .65f && Target.X > 200.f &&
		FMath::Abs(Target.Y) < Target.X * .4f &&
		FVector2D::Distance(Pose, NavigationGoal) > 400.f
		? FMath::Min(120.f, Motion.ForwardSpeedCmPerSec) : 0.f;
	// Immediately after a physical pickup the fork tips and load are inside
	// the bay. A short, checked withdrawal creates room for a forward turn.
	const bool bAllowLoadedWithdrawal = bCarryingLoad && !bNavigationPickupTask && ActiveWorkStation == INDEX_NONE &&
		FVector::Dist2D(GetActorLocation(), AutoInsertionStartLocation) < 300.f && Target.X < -5.f;
	const bool bAllowRackAlignment = bCarryingLoad && ActiveRackSlot != INDEX_NONE &&
		FVector2D::Distance(Pose, NavigationGoal) < 200.f &&
		FMath::Abs(FMath::UnwindRadians(RackApproach.Heading - FMath::DegreesToRadians(GetActorRotation().Yaw))) > FMath::DegreesToRadians(8.f);
	const FVector PickupLocal = bNavigationPickupTask && NavigationPickupTarget.IsValid()
		? GetActorTransform().InverseTransformPosition(NavigationPickupTarget->GetActorLocation()) : FVector::ZeroVector;
	const bool bAllowPickupReposition = bNavigationPickupTask && !bCarryingLoad &&
		((FVector2D::Distance(Pose, NavigationGoal) < 500.f || Target.X < -100.f) &&
		((PickupLocal.X > 220.f && PickupLocal.X < 1000.f) || Target.X < -100.f) &&
		(FMath::Abs(Target.Y) > 80.f || Target.X < 0.f ||
		FMath::Abs(FMath::UnwindRadians(NavigationPickupHeadingWorldRad - FMath::DegreesToRadians(GetActorRotation().Yaw))) > FMath::DegreesToRadians(10.f)));
	for (const int32 HorizonSteps : {25, 8})
	{
		for (float Speed:{-20.f, -4.f, -2.f, -.5f, -.25f, 0.f, .25f, .5f, 1.f, 2.f, 4.f, 8.f, 15.f, ChargeCruise * .75f, ChargeCruise, (bBridgingScan || S->GetConfidence()<.45f) ? 15.f : 30.f, (bBridgingScan || S->GetConfidence()<.45f) ? 30.f : 60.f, CruiseSpeed})
		for (float Steering : {-1.f, -.5f, 0.f, .5f, 1.f})
		{
			if (Speed == 0.f || (Speed < 0.f && !FactoryServiceGoal.IsSet() && !bAllowLoadedWithdrawal && !bAllowRackAlignment && !bAllowPickupReposition)) continue;
			if (bNavigationPickupTask && FMath::Abs(Speed) < 8.f) continue;
			if (FactoryServiceGoal.IsSet())
			{
				const float DockSpeedLimit = DockRemainingCm < 8.f ? 2.f : DockRemainingCm < 30.f ? 8.f : DockRemainingCm < 100.f ? 30.f : DockRemainingCm < 200.f ? 60.f : FMath::Max(60.f, ChargeCruise);
				if (FMath::Abs(Speed) > DockSpeedLimit) continue;
				if (DockRemainingCm > 100.f && Speed > 0.f && Speed < 8.f) continue;
			}
			const float Wheelbase = FMath::Max(1.f, Dimensions.WheelbaseCm);
			const float MaxAngle = FMath::Atan(Wheelbase / FMath::Max(1.f, Motion.AutoFrontTurningRadiusCm));
			const float Rate = FMath::RadiansToDegrees(Speed / Wheelbase * FMath::Tan(Steering * MaxAngle));
			if (bNavigationPickupTask && FVector2D::Distance(Pose, NavigationGoal) < 100.f && FMath::Abs(Rate) > 15.f) continue;
			if (HorizonSteps == 8 && Speed > 8.f) continue;

			if (bBridgingScan && (FMath::Abs(Speed) > 15.f || FMath::Abs(Rate) > 15.f)) continue;
			FVector2D P=FVector2D::ZeroVector; float A=0.f; bool Clear=true;
			for (int32 Step=0; Step < HorizonSteps && Clear; ++Step)
			{
				P+=NavRotate(FVector2D(Speed*.1f,0),A);
				A+=FMath::DegreesToRadians(Rate)*.1f;
				for (const FLocalObstacle& Obstacle : Obstacles)
				{
					const FVector2D Q = NavRotate(FVector2D(Obstacle.Position.X, Obstacle.Position.Y) - P, -A);
					if (ClearanceFromParts(FVector(Q.X, Q.Y, Obstacle.Position.Z)) < Obstacle.RequiredClearance) { Clear = false; break; }
				}
			}
			if (!Clear) continue;
			const FVector2D Remaining=Target-P;
			const float TravelHeading = A + (Speed < 0.f ? PI : 0.f);
			const float Heading=FMath::Abs(FMath::UnwindRadians(FMath::Atan2(Remaining.Y,Remaining.X)-TravelHeading));
			// Prefer a safe translating arc. A large heading weight made the
			// planner choose a stationary spin repeatedly, even when forward
			// motion was clear. Keep pivot turns for targets well off the nose.
			const float PivotPenalty=Speed==0.f ? 35.f : 0.f;
			float FinalHeadingPenalty = 0.f;
			if ((ActiveWorkStation != INDEX_NONE || bFleetPickupGoal) &&
				(!bRackApproachPrestage || bRackApproachCenterlineStage) && FVector2D::Distance(Pose, NavigationGoal) < 300.f)
			{
				const float DesiredHeading = bFleetPickupGoal
					? FleetPickupHeadingWorldRadians - FMath::DegreesToRadians(GetActorRotation().Yaw) + HeadingNow
					: (ActiveRackSlot == INDEX_NONE ? WorkStations[ActiveWorkStation].Heading :
						RackApproach.Heading - FMath::DegreesToRadians(GetActorRotation().Yaw) + HeadingNow);
				const float Error = FMath::Abs(FMath::UnwindRadians(DesiredHeading - HeadingNow - A));
				FinalHeadingPenalty = Error * (ActiveRackSlot != INDEX_NONE ? 400.f : 100.f);
			}
		if (FactoryServiceHeading.IsSet() && FVector2D::Distance(Pose, NavigationGoal) < 1200.f)
			FinalHeadingPenalty = FMath::Abs(FMath::UnwindRadians(FMath::DegreesToRadians(FactoryServiceHeading.GetValue() - GetActorRotation().Yaw) - A)) *
				(FVector2D::Distance(Pose, NavigationGoal) < 200.f ? 200.f : 100.f);
			if (bNavigationPickupTask && !bNavigationPickupPrestage && FMath::Abs(Target.Y) < 15.f && FVector2D::Distance(Pose, NavigationGoal) < 200.f)
				FinalHeadingPenalty = FMath::Abs(FMath::UnwindRadians(NavigationPickupHeadingWorldRad - FMath::DegreesToRadians(GetActorRotation().Yaw) - A)) * 250.f;
			else if (bNavigationPickupTask && !bNavigationPickupPrestage && FMath::Abs(Target.Y) < 15.f && FVector2D::Distance(Pose, NavigationGoal) < 650.f)
				FinalHeadingPenalty = FMath::Abs(FMath::UnwindRadians(NavigationPickupHeadingWorldRad - FMath::DegreesToRadians(GetActorRotation().Yaw) - A)) * 100.f;
			// When the route starts behind the truck, forward motion must first
			// make a turning arc. Reward reducing the heading error enough to
			// outweigh the temporary increase in distance to that waypoint.
			const float HeadingWeight = (bNavigationPickupTask || bCarryingLoad) && Target.X < -100.f ? 600.f :
				(bNavigationPickupTask && FVector2D::Distance(Pose, NavigationGoal) < 500.f && FMath::Abs(Target.Y) > 15.f ? 350.f : 30.f);
			const bool bStraightAisle = Target.X > 100.f && FMath::Abs(Target.Y) < 40.f;
			const float StraightPenalty = bStraightAisle ? .6f : .1f;
			// A waypoint directly behind the loaded truck gives equal scores to
			// both turning arcs. Break that tie toward the rack-side route rather
			// than relying on the order of steering candidates in the loop.
			float WrongTurnPenalty = 0.f;
			if (bCarryingLoad && ActiveRackSlot != INDEX_NONE && Target.X < -50.f &&
				FMath::Abs(Rate) > 1.f)
			{
				const FVector2D RackLocal = NavRotate(FVector2D(RackApproach.WorldPosition - GetActorLocation()),
					-FMath::DegreesToRadians(GetActorRotation().Yaw));
				if (FMath::Abs(RackLocal.Y) > 100.f && Rate * RackLocal.Y < 0.f)
					WrongTurnPenalty = 60.f;
			}
            // For a waypoint off the front corner, prefer turning toward it;
            // all candidate arcs still pass the same physical clearance test.
            if (Target.X > 0.f && FMath::Abs(Target.Y) > 40.f && Rate * Target.Y < -1.f)
                WrongTurnPenalty += 120.f;
			const float Score=(Target.Size()-Remaining.Size())-Heading*HeadingWeight-
				FMath::Abs(Rate)*StraightPenalty-
				(bStraightAisle ? FMath::Abs(Rate-CurrentYawRateDegPerSec)*.2f : 0.f)-
				WrongTurnPenalty-PivotPenalty-FinalHeadingPenalty;
			if (Score>Best) { Best=Score; BestSpeed=Speed; BestRate=Rate; }
		}
			if (Best != -BIG_NUMBER) break;
	}
	if (Best == -BIG_NUMBER)
	{
		const FString Reason = FString::Printf(TEXT("전진·회전 공간 부족 (%d개 근접 측정점, 적재 %s)"),
			Obstacles.Num(), bCarryingLoad ? TEXT("감지") : TEXT("미감지"));
		if (!TryNavigationBackOut(Reason)) BeginNavigationRecovery(Reason);
		return;
	}
	if (bFrameSlow)
	{
		const float SlowFrameScale = FMath::Clamp(.15f / FMath::Max(.15f, Dt), .35f, 1.f);
		BestSpeed *= SlowFrameScale;
		BestRate *= SlowFrameScale;
	}
	// Simulation collision guard is separate from sensor-based planning.
	// Sweep all physical parts at small increments, including yaw, to stop for
	// objects hidden by self-occlusion and low pallets missed between beams.
	FCollisionQueryParams Params(SCENE_QUERY_STAT(NavigationGuard),false,this);
	if (CarriedPallet) Params.AddIgnoredActor(CarriedPallet.Get());
	for (const auto& Pallet : SupportedLoadActors) if (Pallet.IsValid()) Params.AddIgnoredActor(Pallet.Get());
	FCollisionObjectQueryParams Objects;
	Objects.AddObjectTypesToQuery(ECC_WorldStatic); Objects.AddObjectTypesToQuery(ECC_WorldDynamic);
	Objects.AddObjectTypesToQuery(ECC_PhysicsBody); Objects.AddObjectTypesToQuery(ECC_Pawn);
	for (int32 I=1; I<=5; ++I)
	{
		const float T=Dt*I/5.f;
		const FQuat Rotation=FQuat(FVector::UpVector,FMath::DegreesToRadians(BestRate*T))*GetActorQuat();
		const FVector Translation=GetActorLocation()+GetActorForwardVector()*BestSpeed*T;
		const FTransform Proposed(Rotation,Translation,GetActorScale3D());
		for (const UBoxComponent* Part:Parts)
		{
			const FTransform Relative=Part->GetComponentTransform().GetRelativeTransform(GetActorTransform());
			const FTransform End=Relative*Proposed;
			FHitResult Hit;
			if (GetWorld()->SweepSingleByObjectType(Hit,Part->GetComponentLocation(),End.GetLocation(),End.GetRotation(),Objects,
				FCollisionShape::MakeBox(Part->GetScaledBoxExtent()),Params))
			{
				const FVector PartDelta = End.GetLocation() - Part->GetComponentLocation();
				const FVector EscapeNormal = Hit.Normal.GetSafeNormal();
				// A pre-existing overlap must not prevent a straight movement out
				// of it. Normal movement and rotation sweeps still guard every tick.
				if (Hit.bStartPenetrating && FMath::Abs(BestRate) < 1.f && !EscapeNormal.IsNearlyZero() &&
					FVector::DotProduct(PartDelta, EscapeNormal) > KINDA_SMALL_NUMBER) continue;
				if (!Hit.bStartPenetrating && Hit.GetActor() && Hit.GetActor() != NavigationPickupTarget.Get())
				{
					const FVector LocalImpact = GetActorTransform().InverseTransformPosition(Hit.ImpactPoint);
					const FIntPoint BlockedCell = NavCell(Pose + NavRotate(FVector2D(LocalImpact.X, LocalImpact.Y), HeadingNow));
					if (BlockedCell != NavCell(Pose) && BlockedCell != NavCell(NavigationGoal))
						NavigationAvoidUntil.Add(BlockedCell, Now + (Cast<AAutomatedForklift>(Hit.GetActor()) ? 5.0 : 20.0));
				}
				UE_LOG(LogTemp, Warning, TEXT("[NAV_GUARD] vehicle=%d actor=%s part=%s initial=%d hitTime=%.3f speed=%.1f yawRate=%.1f"),
					FleetId + 1, *GetNameSafe(Hit.GetActor()), *GetNameSafe(Part), Hit.bStartPenetrating, Hit.Time, BestSpeed, BestRate);
				const FString Reason = FString::Printf(TEXT("충돌 방지: %s"), *GetNameSafe(Hit.GetActor()));
				if (!TryNavigationBackOut(Reason)) BeginNavigationRecovery(Reason);
				return;
			}
		}
	}
	DriveInput = BestSpeed / FMath::Max(BestSpeed >= 0.f ? Motion.ForwardSpeedCmPerSec : Motion.ReverseSpeedCmPerSec, 1.f);
	const float MaxSteerAngle = FMath::Atan(FMath::Max(1.f, Dimensions.WheelbaseCm) / FMath::Max(1.f, Motion.AutoFrontTurningRadiusCm));
	SteerInput = FMath::Clamp(FMath::Atan(FMath::DegreesToRadians(BestRate) * Dimensions.WheelbaseCm / BestSpeed) / MaxSteerAngle, -1.f, 1.f);
	if (bNavigationPickupTask && Now - NavigationPickupDiagnosticTime >= 1.f)
	{
		NavigationPickupDiagnosticTime = Now;
		UE_LOG(LogTemp, Log, TEXT("[TARGET_NAV] target=%s distance=%.1f local=(%.1f,%.1f) headingError=%.1f speed=%.1f rate=%.1f"), *GetNameSafe(NavigationPickupTarget.Get()), FVector2D::Distance(Pose, NavigationGoal), Target.X, Target.Y,
			FMath::RadiansToDegrees(FMath::UnwindRadians(NavigationPickupHeadingWorldRad - FMath::DegreesToRadians(GetActorRotation().Yaw))), BestSpeed, BestRate);
	}
	NavigationStatus=FString::Printf(TEXT("%s: %s %.0fcm/s / 조향 %.0f°/s"),bUsingFactoryOdometry ? TEXT("Factory 위치로 주행") : (bNavigationGoalIsManual ? TEXT("목표 주행") : TEXT("랜덤 순찰")),BestSpeed < 0.f ? TEXT("후진") : TEXT("전진"),FMath::Abs(BestSpeed),BestRate);
}

bool AAutomatedForklift::SelectExplorationGoal(FVector2D Start)
{
	const auto* S=FindComponentByClass<UForkliftSlamComponent>();
	if (!S) return false;
	if (!bRackRowsScanned) ResolveWorkStations(*S, Start);
	const bool bFactoryRoute = HasFactoryRackRows();
	const float HalfWidth = GetNavigationHalfWidth();
	const float Radius = FMath::Max(HalfWidth + 25.f, 100.f);
	const FVector WorldStart = GetActorLocation();
	const float MapToWorldYaw = FMath::DegreesToRadians(GetActorRotation().Yaw) - GetNavigationHeading(*S);
	TMap<FIntPoint, bool> CheckedAisles;

	TSet<FIntPoint> Known, Blocked;
	const int32 Padding=FMath::CeilToInt((HalfWidth + 25.f) / 40.f);
	if (!bFactoryRoute) for (const auto& E:S->GetCells())
	{
		const FIntPoint C=NavCell(FVector2D(E.Key.X+.5,E.Key.Y+.5)*S->CellCm);
		if (E.Value<0) Known.Add(C);
		if (E.Value>=3)
			for (int32 X=-Padding; X<=Padding; ++X)
				for (int32 Y=-Padding; Y<=Padding; ++Y)
					if (X*X+Y*Y<=Padding*Padding) Blocked.Add(C+FIntPoint(X,Y));
	}
	const auto CanTraverse = [&](const FIntPoint& Cell)
	{
		if (!bFactoryRoute) return Known.Contains(Cell) && !Blocked.Contains(Cell);
		if (const bool* Cached = CheckedAisles.Find(Cell)) return *Cached;
		const FVector2D Offset = NavRotate(NavCentre(Cell) - Start, MapToWorldYaw);
		const bool bClear = IsFactoryAisleClear(WorldStart + FVector(Offset.X, Offset.Y, 0.f), Radius);
		CheckedAisles.Add(Cell, bClear);
		return bClear;
	};
	const FIntPoint Begin=NavCell(Start);
	if (Blocked.Contains(Begin)) return false;
	TArray<FIntPoint> Queue; Queue.Add(Begin);
	TMap<FIntPoint,FIntPoint> Parent;
	TMap<FIntPoint,int32> Distance; Distance.Add(Begin,0);
	const FIntPoint Dirs[]={FIntPoint(1,0),FIntPoint(-1,0),FIntPoint(0,1),FIntPoint(0,-1)};
	FIntPoint Best=Begin, Fallback=Begin;
	int32 CandidateCount=0, FallbackCount=0;
	const double Now=GetWorld()->GetTimeSeconds();
	for (auto It=ExplorationBlockedUntil.CreateIterator(); It; ++It)
		if (It.Value()<=Now) It.RemoveCurrent();
	for (int32 I=0; I<Queue.Num() && I<12000; ++I)
	{
		const FIntPoint C=Queue[I];
		for (FIntPoint D:Dirs)
		{
			const FIntPoint N=C+D;
			if (!Distance.Contains(N) && (!bFactoryRoute || Distance[C] < 24) && CanTraverse(N))
			{
				Distance.Add(N,Distance[C]+1); Parent.Add(N,C); Queue.Add(N);
			}
		}
		const FVector2D Point=NavCentre(C);
		const float Travel=FVector2D::Distance(Start,Point);
		if (Travel < (bFactoryRoute ? 120.f : 250.f) || Travel > 1200.f) continue;
		bool RecentlyBlocked=false;
		for (const auto& Entry:ExplorationBlockedUntil)
			if (FVector2D::Distance(NavCentre(Entry.Key),Point)<200.f) { RecentlyBlocked=true; break; }
		if (RecentlyBlocked) continue;
		// Reservoir sampling gives each reachable free cell equal probability.
		// Revisit old destinations when necessary so patrol can continue.
		if (FMath::RandHelper(++FallbackCount)==0) Fallback=C;
		bool Visited=false;
		for (FVector2D Old:ExplorationVisited)
			if (FVector2D::Distance(Old,Point)<200.f) { Visited=true; break; }
		if (!Visited && FMath::RandHelper(++CandidateCount)==0) Best=C;
	}
	if (Best==Begin) Best=Fallback;
	if (Best==Begin) return false;
	NavigationGoal=NavCentre(Best);
	bNavigationGoalSet=true;
	bNavigationGoalIsManual=false;
	NavigationRoute.Reset();
	for (FIntPoint C=Best; C!=Begin; C=Parent[C]) NavigationRoute.Insert(NavCentre(C),0);
	NavigationProgressPosition=Start;
	NavigationProgressTime=GetWorld()->GetTimeSeconds();
	NavigationReplanTime=NavigationProgressTime+1.f;
	return true;
}
