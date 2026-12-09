#include "Forklift/ForkliftTransportComponent.h"
#include "Forklift/AutomatedForklift.h"
#include "Forklift/Pallet.h"
#include "Forklift/WoodPallet.h"
#include "Components/BoxComponent.h"
#include "Components/TextRenderComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Engine/World.h"
#include "Engine/StaticMeshActor.h"
#include "Materials/MaterialInterface.h"
#include "EngineUtils.h"
#include "HttpModule.h"
#include "Interfaces/IHttpResponse.h"
#include "Interfaces/IHttpRequest.h"
#include "Serialization/JsonSerializer.h"
#include "Dom/JsonObject.h"
#include "TimerManager.h"
#include "Forklift/ForkliftSlamComponent.h"
#include "Forklift/ForkliftSafetyZone.h"
#include "Forklift/ForkliftFleetManager.h"
#include "Misc/CommandLine.h"
#include "Misc/Parse.h"

#include "HAL/IConsoleManager.h"
#if WITH_EDITOR
#include "Editor/EditorPerformanceSettings.h"
#endif

namespace
{
int32 ActiveTransportSimulations = 0;
int32 PreviousIdleMode = 0, PreviousSlateThrottle = 0;
#if WITH_EDITOR
bool PreviousEditorThrottle = false;
#endif
void SetTransportBackgroundPolicy(bool Active)
{
    if (Active ? ++ActiveTransportSimulations != 1 : --ActiveTransportSimulations != 0) return;
    IConsoleVariable* Idle = IConsoleManager::Get().FindConsoleVariable(TEXT("t.IdleWhenNotForeground"));
    IConsoleVariable* Slate = IConsoleManager::Get().FindConsoleVariable(TEXT("Slate.bAllowThrottling"));
    if (Active)
    {
        if (Idle) PreviousIdleMode = Idle->GetInt();
        if (Slate) PreviousSlateThrottle = Slate->GetInt();
#if WITH_EDITOR
        auto* Settings = GetMutableDefault<UEditorPerformanceSettings>();
        PreviousEditorThrottle = Settings->bThrottleCPUWhenNotForeground;
        Settings->bThrottleCPUWhenNotForeground = false;
#endif
    }
#if WITH_EDITOR
    else GetMutableDefault<UEditorPerformanceSettings>()->bThrottleCPUWhenNotForeground = PreviousEditorThrottle;
#endif
    if (Idle) Idle->Set(Active ? 0 : PreviousIdleMode, ECVF_SetByCode);
    if (Slate) Slate->Set(Active ? 0 : PreviousSlateThrottle, ECVF_SetByCode);
    UE_LOG(LogTemp, Log, TEXT("Transport background policy: active=%d idle=%d slate=%d"), Active, Idle ? Idle->GetInt() : -1, Slate ? Slate->GetInt() : -1);
}
}


UForkliftTransportComponent::UForkliftTransportComponent()
{
	PrimaryComponentTick.bCanEverTick = true;
	PrimaryComponentTick.TickInterval = .1f;
}

void UForkliftTransportComponent::BeginPlay()
{
	Super::BeginPlay();
    if (GetWorld()->IsGameWorld()) { SetTransportBackgroundPolicy(true); bBackgroundPolicyHeld = true; }
	Forklift = Cast<AAutomatedForklift>(GetOwner());
	BatteryPercent = FMath::Clamp(InitialBatteryPercent, 0.f, 100.f);
	FParse::Value(FCommandLine::Get(), TEXT("BatteryInitialPercent="), BatteryPercent);
	BatteryPercent = FMath::Clamp(BatteryPercent, 0.f, 100.f);
	Session = FGuid::NewGuid().ToString(EGuidFormats::Digits);
	if (Forklift.IsValid())
		GetWorld()->GetTimerManager().SetTimer(PollTimer, this, &UForkliftTransportComponent::Sync, .2f, true, 1.f);
}

void UForkliftTransportComponent::TickComponent(float Dt, ELevelTick Type, FActorComponentTickFunction* Function)
{
	Super::TickComponent(Dt, Type, Function);
	if (Forklift.IsValid() && !bAreasBuilt) { Forklift->ScanRackRows(); BuildFactoryAreas(); }
	UpdateBattery(Dt);
	if (Forklift.IsValid() && Forklift->GetFleetId() == 0) UpdateAutoJobs();
}

FBox2D UForkliftTransportComponent::BatteryPanelRect(float ViewWidth)
{
	const float Width = FMath::Min(220.f, ViewWidth * .32f);
	const float X = FMath::Max(12.f, (ViewWidth - Width) * .5f);
	return FBox2D(FVector2D(X,12.f), FVector2D(X + Width,56.f));
}

bool UForkliftTransportComponent::SetBatteryForTest(float RequestedPercent)
{
	if (!FMath::IsFinite(RequestedPercent) || RequestedPercent < 0.f || RequestedPercent > 100.f)
	{
		BatteryTestMessage = TEXT("잔량 테스트 거부: 0~100% 값을 입력하세요");
		return false;
	}
	if (IsChargingMotionLocked())
	{
		BatteryTestMessage = TEXT("잔량 테스트 잠김: 충전을 취소하고 접점 해제를 기다리세요");
		return false;
	}
	BatteryPercent = RequestedPercent;
    if (RequestedPercent > LowBatteryPercent && bChargeRequested)
    {
        if (ChargeState == TEXT("returning") && Forklift.IsValid()) Forklift->StopNavigation();
        bChargeRequested = false; ChargeState = TEXT("idle"); ChargeRetryAt = 0.f;
    }
	// A fresh operator test explicitly re-arms automatic return after a prior cancel.
	bAutoChargeSuppressed = false;
	bDockChargeInhibited = false;
	if (ChargeState == TEXT("failed")) ChargeState = TEXT("idle");
	BatteryTestMessage = FString::Printf(TEXT("테스트 잔량 %.1f%% 적용 · %.0f%% 이하 자동 충전 복귀"), BatteryPercent, LowBatteryPercent);
	ChargeMessage = BatteryTestMessage;
	UE_LOG(LogTemp, Log, TEXT("Battery test applied: %.2f%%, auto-return threshold %.1f%%"), BatteryPercent, LowBatteryPercent);
	return true;
}

bool UForkliftTransportComponent::IsChargingMotionLocked() const
{
	return bContactsEngaged || ChargeState == TEXT("connecting") || ChargeState == TEXT("disconnecting");
}

void UForkliftTransportComponent::BeginDisconnect(const FString& Reason)
{
	// Open the electrical contactor first; only then release the mechanical shoes.
	DeliveredChargePowerKW = 0.f;
	bChargeContactorClosed = false;
	bChargeRequested = false;
	bDockChargeInhibited = true;
	DisconnectSeconds = 0.f;
	ChargeState = TEXT("disconnecting");
	ChargeMessage = Reason + TEXT(" · 전류 차단 후 접점 해제 중");
}

void UForkliftTransportComponent::ApplyChargingInterlock()
{
	AAutomatedForklift* Truck = Forklift.Get();
	if (!Truck || !IsChargingMotionLocked()) return;
	if (ChargeState != TEXT("disconnecting") &&
		(FMath::Abs(Truck->DriveInput) > .01f || FMath::Abs(Truck->SteerInput) > .01f ||
		FMath::Abs(Truck->LiftInput) > .01f || FMath::Abs(Truck->ReachInput) > .01f))
		BeginDisconnect(TEXT("수동 조작 요청"));
	Truck->DriveInput = Truck->SteerInput = Truck->LiftInput = Truck->ReachInput = Truck->SideShiftInput = 0.f;
	Truck->AutoDriveInput = Truck->AutoSteerInput = Truck->AutoLiftInput = Truck->AutoReachInput = Truck->AutoSideShiftInput = 0.f;
}

void UForkliftTransportComponent::RequestCharging(bool bCancel)
{
	AAutomatedForklift* Truck = Forklift.Get();
	if (!Truck) return;
	if (bCancel)
	{
		if (ChargeState == TEXT("returning")) Truck->StopNavigation();
		bAutoChargeSuppressed = bDockChargeInhibited = true;
		if (IsChargingMotionLocked()) { BeginDisconnect(TEXT("충전 취소")); return; }
		bChargeRequested = false; ChargeState = TEXT("idle");
		ChargeMessage = TEXT("충전 요청 취소: 수동 주행 가능"); return;
	}
	if (ChargeState == TEXT("disconnecting")) return;
	bChargeRequested = true;
	bAutoChargeSuppressed = bDockChargeInhibited = false;
	ChargeRetryAt = 0.f;
	if (ChargeState != TEXT("returning") && ChargeState != TEXT("charging") && ChargeState != TEXT("connecting")) ChargeState = TEXT("waiting");
	ChargeMessage = TEXT("접점 충전 요청: 도킹 및 승인 조건 확인 중");
}

void UForkliftTransportComponent::UpdateChargingStations()
{
    AAutomatedForklift* Truck = Forklift.Get();
    if (!Truck) return;
    FVector Centre = ChargingDock;
    for (const FFactoryArea& Area : FactoryAreas)
        if (Area.Id == TEXT("CHARGING")) Centre = FVector(Area.Bounds.GetCenter().X, Area.Bounds.GetCenter().Y + 100.f, Truck->GetActorLocation().Z);
    bool Occupied[3] = {false, false, false};
    bool Busy[3] = {false, false, false};
    for (TActorIterator<AAutomatedForklift> It(GetWorld()); It; ++It)
    {
        auto* Other = It->FindComponentByClass<UForkliftTransportComponent>();
        if (!Other) continue;
        const bool Reserved = Other->ChargeState == TEXT("returning") || Other->IsChargingMotionLocked();
        if (Other != this && Reserved && Other->ChargingBay >= 0 && Other->ChargingBay < 3) Occupied[Other->ChargingBay] = true;
        if (Other->IsChargingMotionLocked() && Other->ChargingBay >= 0 && Other->ChargingBay < 3) Busy[Other->ChargingBay] = true;
        if (Other != this)
            for (int32 Bay=0; Bay<3; ++Bay)
                if (FVector::Dist2D(It->GetActorLocation(), Centre + FVector((Bay-1)*500.f,0,0)) < 220.f) Occupied[Bay] = true;
    }
    if (ChargeState != TEXT("returning") && !IsChargingMotionLocked())
    {
        float Best = TNumericLimits<float>::Max(); int32 Selected = INDEX_NONE;
        for (int32 Bay : {1, 0, 2})
        {
            if (Occupied[Bay]) continue;
            const float Distance = FVector::Dist2D(Truck->GetActorLocation(), Centre + FVector((Bay-1)*500.f,0,0));
            if (Distance < Best) { Best=Distance; Selected=Bay; }
        }
        bChargingBayAvailable = Selected != INDEX_NONE;
        if (bChargingBayAvailable) ChargingBay = Selected;
    }
    ChargingDock = Centre + FVector((ChargingBay-1)*500.f,0,0);
    int32 Rails[3] = {0,0,0};
    for (TActorIterator<AStaticMeshActor> It(GetWorld()); It; ++It)
    {
        const FString Label = It->GetActorNameOrLabel();
        if (!Label.StartsWith(TEXT("FactoryZone_CHARGING"))) continue;
        const int32 Bay = Label.Contains(TEXT("SIDE0")) ? 0 : Label.Contains(TEXT("SIDE2")) ? 2 : 1;
        if (Label.Contains(TEXT("ContactRail"))) ++Rails[Bay];
        if (Label.Contains(TEXT("DockPad")) || Label.Contains(TEXT("StatusLight")))
            It->GetStaticMeshComponent()->SetMaterial(0, LoadObject<UMaterialInterface>(nullptr, Busy[Bay]
                ? TEXT("/Game/DigitalTwin/FactoryAssets/M_ChargingBusy.M_ChargingBusy")
                : TEXT("/Game/DigitalTwin/FactoryAssets/M_Walkway.M_Walkway")));
    }
    bStationContactsAvailable = Rails[ChargingBay] == 2;
}

void UForkliftTransportComponent::UpdateBattery(float Dt)
{
	AAutomatedForklift* Truck = Forklift.Get();
	if (!Truck || !bAreasBuilt) return;
	UpdateChargingStations();

	const FVector Offset = Truck->GetActorLocation() - ChargingDock;
	const float Distance = FVector::Dist2D(ChargingDock, Truck->GetActorLocation());
	const float HeadingError = FMath::Abs(FMath::FindDeltaAngleDegrees(Truck->GetActorRotation().Yaw, -90.f));
	const float RequiredContactExtensionCm = Truck->GetActorLocation().Z - Truck->BodyCollision->GetScaledBoxExtent().Z + 5.f - ChargingFloorZ - 6.f;
	// Spring-loaded shoe travel is bounded; it cannot bridge an arbitrary height.
	const bool bHeightAligned = RequiredContactExtensionCm >= -2.f && RequiredContactExtensionCm <= 12.f;
	for (const auto& WeakShoe : VehicleContactShoes)
		if (UStaticMeshComponent* Shoe = WeakShoe.Get())
		{
			FVector Local = Shoe->GetRelativeLocation();
			Local.Z = -Truck->BodyCollision->GetScaledBoxExtent().Z + 5.f - (bContactsEngaged ? FMath::Clamp(RequiredContactExtensionCm, 0.f, 12.f) : 0.f);
			Shoe->SetRelativeLocation(Local);
		}
	const bool bAligned = bChargingBayAvailable && bStationContactsAvailable && bHeightAligned && FMath::Abs(Offset.X) <= ContactLateralToleranceCm && FMath::Abs(Offset.Y) <= ContactLongitudinalToleranceCm && HeadingError <= ContactYawToleranceDeg;
	const bool bStopped = FMath::Abs(Truck->CurrentForwardSpeedCmPerSec) < .5f && FMath::Abs(Truck->DriveInput) < .01f && FMath::Abs(Truck->AutoDriveInput) < .01f;
	const bool bSafe = Truck->SupportedLoadActors.IsEmpty() && Truck->LiftCm <= 30.f && Truck->ReachCm <= 5.f &&
		!Truck->IsNavigationActive() && !Truck->IsAutoPickupMotionActive() && Truck->PendingWorkStation == INDEX_NONE &&
		Truck->TransportPhase == AAutomatedForklift::ETransportPhase::None && Truck->RackDropPhase == AAutomatedForklift::ERackDropPhase::Idle;
	const bool bApproved = bStationContactsAvailable && bChargerPowered && bBmsChargeAllowed && BatteryTemperatureC >= 0.f && BatteryTemperatureC <= 45.f;
	const float SimSeconds = FMath::Max(0.f, Dt) * FMath::Max(1.f, BatteryTimeScale);
	DeliveredChargePowerKW = 0.f;
	if (Distance > 250.f) bDockChargeInhibited = false;
	if (ChargeState == TEXT("disconnecting"))
	{
		DisconnectSeconds += Dt;
		if (DisconnectSeconds >= 1.f)
		{
			bContactsEngaged = false; ChargeState = TEXT("idle");
			ChargeMessage = TEXT("접점 해제 완료: 주행 가능");
		}
		return;
	}
	if (ChargeState == TEXT("connecting") || ChargeState == TEXT("charging"))
	{
		if (!bAligned || !bStopped || !bSafe || !bApproved)
		{ BeginDisconnect(!bApproved ? TEXT("충전기/BMS 승인 해제 또는 온도 범위 이탈") : TEXT("도킹 접점 또는 정지 조건 해제")); return; }
		if (ChargeState == TEXT("connecting"))
		{
			ContactDwellSeconds += Dt;
			ChargeMessage = TEXT("접점 감지: 정지 유지 및 충전기/BMS 승인 확인 중");
			if (ContactDwellSeconds >= 2.f) { bChargeContactorClosed = true; ChargeState = TEXT("charging"); }
			return;
		}
		// Approximate Li-ion CC/CV behaviour: taper above 80% SOC. Not a hardware BMS.
		const float Taper = BatteryPercent <= 80.f ? 1.f : FMath::Clamp((100.f - BatteryPercent) / 20.f, .05f, 1.f);
		DeliveredChargePowerKW = bChargeContactorClosed ? ChargePowerKW * Taper : 0.f;
		BatteryPercent = FMath::Min(ChargeTargetPercent, BatteryPercent + DeliveredChargePowerKW * SimSeconds / (3600.f * FMath::Max(1.f, BatteryCapacityKWh)) * 100.f);
		ChargeMessage = FString::Printf(TEXT("접점 충전 %s %.1fkW / %.0fA · %.1f%%"), BatteryPercent <= 80.f ? TEXT("CC") : TEXT("CV 근사"), DeliveredChargePowerKW, DeliveredChargePowerKW * 1000.f / 48.f, BatteryPercent);
		if (BatteryPercent >= 80.f && bQueuedWorkWaiting)
		{
			BeginDisconnect(TEXT("80% 충전 완료: 대기 작업 재개"));
			return;
		}
		if (BatteryPercent >= ChargeTargetPercent) BeginDisconnect(TEXT("목표 잔량 충전 완료"));
		return;
	}
	const float PowerKW = .25f + FMath::Abs(Truck->CurrentForwardSpeedCmPerSec) / 195.f * 3.f + FMath::Abs(Truck->LiftInput) * 5.f + FMath::Abs(Truck->ReachInput);
	BatteryPercent = FMath::Max(0.f, BatteryPercent - PowerKW * SimSeconds / (3600.f * FMath::Max(1.f, BatteryCapacityKWh)) * 100.f);
	if (!bChargeRequested && !bDockChargeInhibited && bStopped && bSafe && BatteryPercent < ChargeTargetPercent - 2.f && Distance < 200.f)
		RequestCharging(false);
	if (!bChargeRequested && BatteryPercent <= LowBatteryPercent && !bAutoChargeSuppressed) RequestCharging(false);
	if (!bChargeRequested) return;
    if (!bChargingBayAvailable) { ChargeState = TEXT("waiting"); ChargeMessage = TEXT("충전 대기: 사용 가능한 충전 자리 없음"); return; }
	if (ChargeState == TEXT("returning"))
	{
		if (Truck->IsNavigationActive())
		{
			// Local contact feedback completes docking even if SLAM is stale or
			// the navigation controller is waiting on a tighter pose threshold.
			if (bAligned && bStopped && Truck->SupportedLoadActors.IsEmpty() &&
				Truck->LiftCm <= 30.f && Truck->ReachCm <= 5.f && !Truck->IsAutoPickupMotionActive() &&
				Truck->TransportPhase == AAutomatedForklift::ETransportPhase::None &&
				Truck->RackDropPhase == AAutomatedForklift::ERackDropPhase::Idle)
			{
				Truck->StopNavigation();
				ChargeMessage = TEXT("접점 정렬 확인: 주행 종료 후 충전 승인 확인");
				return;
			}
			ChargeMessage = FString::Printf(TEXT("접점 도킹: 오차 좌우 %.1fcm / 전후 %.1fcm / 방향 %.1f도"), FMath::Abs(Offset.X), FMath::Abs(Offset.Y), HeadingError);
			return;
		}
		if (!bAligned) { bChargeRequested = false; bAutoChargeSuppressed = bDockChargeInhibited = true; ChargeState = TEXT("failed"); ChargeMessage = TEXT("도킹 정렬 미완료: ") + Truck->NavigationStatus; return; }
	}
	ChargeState = TEXT("waiting");
	if (!JobId.IsEmpty() && !bJobTerminal) { ChargeMessage = TEXT("충전 대기: 현재 운반 작업 완료 후 복귀"); return; }
	if (!Truck->SupportedLoadActors.IsEmpty()) { ChargeMessage = TEXT("충전 대기: 팔레트를 내려놓으세요"); return; }
	if (!bSafe) { ChargeMessage = TEXT("충전 대기: 자동 동작 종료 / 포크 30cm 이하 / 리치 복귀 필요"); return; }
	if (!bStopped) { ChargeMessage = TEXT("충전 대기: 주행을 멈추세요"); return; }
	if (!bApproved) { ChargeMessage = TEXT("충전 대기: 충전기 전원·BMS 승인·배터리 온도(0~45C) 확인 필요"); return; }
	if (BatteryPercent >= ChargeTargetPercent) { bChargeRequested = false; ChargeState = TEXT("idle"); ChargeMessage = TEXT("배터리 충분: 충전 불필요"); return; }
	if (bAligned)
	{
		bContactsEngaged = true; bChargeContactorClosed = false; ContactDwellSeconds = 0.f;
		ChargeState = TEXT("connecting"); ChargeMessage = TEXT("접점 연결: 충전기/BMS 승인 확인 중"); return;
	}
	const auto* Slam = Truck->FindComponentByClass<UForkliftSlamComponent>();
	if (!Slam || !Slam->IsTrackingFresh(GetWorld()->GetTimeSeconds())) { ChargeMessage = TEXT("충전 대기: LiDAR 위치 추적 준비 중"); return; }
	if (GetWorld()->GetTimeSeconds() < ChargeRetryAt) return;
	ChargeRetryAt = GetWorld()->GetTimeSeconds() + 5.f;
	Truck->GoToServicePoint(ChargingDock);
	if (Truck->IsNavigationActive()) { ChargeState = TEXT("returning"); ChargeMessage = TEXT("접점 충전소 정밀 도킹 경로 설정됨"); }
	else { bChargeRequested = false; bAutoChargeSuppressed = bDockChargeInhibited = true; ChargeState = TEXT("failed"); ChargeMessage = TEXT("충전 경로 없음: ") + Truck->NavigationStatus; }
}

void UForkliftTransportComponent::EndPlay(const EEndPlayReason::Type Reason)
{
	GetWorld()->GetTimerManager().ClearTimer(PollTimer);
    if (bBackgroundPolicyHeld) { SetTransportBackgroundPolicy(false); bBackgroundPolicyHeld = false; }
	Super::EndPlay(Reason);
}

FString UForkliftTransportComponent::PalletId(const AActor* Actor) const
{
	if (const APallet* Pallet = Cast<APallet>(Actor)) return Pallet->PalletId.ToString();
	if (const AWoodPallet* Pallet = Cast<AWoodPallet>(Actor)) return Pallet->PalletId.ToString();
	return FString();
}

void UForkliftTransportComponent::SetPalletIds()
{
	TArray<AActor*> Actors;
	TSet<FName> Used;
	for (TActorIterator<APallet> It(GetWorld()); It; ++It) Actors.Add(*It);
	for (TActorIterator<AWoodPallet> It(GetWorld()); It; ++It)
		if (!It->IsPlacementPreview()) Actors.Add(*It);
	Actors.Sort([](const AActor& A, const AActor& B) { return A.GetName() < B.GetName(); });
	for (AActor* Actor : Actors)
	{
		const FName Id(*PalletId(Actor));
		if (!Id.IsNone()) Used.Add(Id);
	}
	TSet<FName> Claimed;
	for (AActor* Actor : Actors)
	{
		FName& Id = Cast<APallet>(Actor) ? Cast<APallet>(Actor)->PalletId : Cast<AWoodPallet>(Actor)->PalletId;
		if (!Id.IsNone() && !Claimed.Contains(Id)) { Claimed.Add(Id); continue; }
		int32 Number = 1;
		FName Candidate;
		do { Candidate = FName(*FString::Printf(TEXT("P-%03d"), Number++)); } while (Used.Contains(Candidate));
		Id = Candidate;
		Used.Add(Id);
		Claimed.Add(Id);
	}
	for (AActor* Actor : Actors)
	{
		TArray<UTextRenderComponent*> Texts;
		Actor->GetComponents(Texts);
		UTextRenderComponent* Label = nullptr;
		for (UTextRenderComponent* Text : Texts)
			if (Text->ComponentHasTag(TEXT("TransportPalletId"))) { Label = Text; break; }
		if (!Label)
		{
			Label = NewObject<UTextRenderComponent>(Actor);
			Actor->AddInstanceComponent(Label);
			Label->ComponentTags.Add(TEXT("TransportPalletId"));
			Label->SetupAttachment(Actor->GetRootComponent());
			Label->SetRelativeLocation(FVector(0, -65, 130));
			Label->SetRelativeRotation(FRotator(0, -90, 0));
			Label->SetWorldSize(20.f);
			Label->SetHorizontalAlignment(EHTA_Center);
			Label->SetTextRenderColor(FColor::Yellow);
			Label->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Label->RegisterComponent();
		}
		Label->SetText(FText::FromString(PalletId(Actor)));
	}
}

void UForkliftTransportComponent::FinishJob(bool bSuccess, const FString& Message)
{
	if (JobId.IsEmpty() || bJobTerminal) return;
	if (AAutomatedForklift* Vehicle = Forklift.Get()) Vehicle->ClearFleetTaskRank(JobId);
	JobStatus = bSuccess ? TEXT("completed") : TEXT("failed");
	JobMessage = Message;
	bJobTerminal = true;
	UE_LOG(LogTemp, Log, TEXT("Transport job %s %s: %s"), *JobId, *JobStatus, *Message);
}

FString UForkliftTransportComponent::FindFactoryArea(const FVector& Position) const
{
	for (const FFactoryArea& Area : FactoryAreas)
		if (Position.X >= Area.Bounds.Min.X && Position.X <= Area.Bounds.Max.X &&
			Position.Y >= Area.Bounds.Min.Y && Position.Y <= Area.Bounds.Max.Y) return Area.Label;
	return TEXT("통로 / 구역 밖");
}

void UForkliftTransportComponent::BuildFactoryAreas()
{
	AAutomatedForklift* Truck = Forklift.Get();
	if (bAreasBuilt || !Truck || !Truck->RackRows[0].IsValid || !Truck->RackRows[5].IsValid) return;
	FBox Building(ForceInit);
	for (TActorIterator<AStaticMeshActor> It(GetWorld()); It; ++It)
		if (It->GetActorNameOrLabel() == TEXT("Factory_Floor")) Building = It->GetComponentsBoundingBox();
	if (!Building.IsValid) return;
	const double Floor = Building.Max.Z;
	ChargingFloorZ = Floor;
	int32 StationRails = 0;
	for (TActorIterator<AStaticMeshActor> It(GetWorld()); It; ++It)
		if (It->GetActorNameOrLabel().StartsWith(TEXT("FactoryZone_CHARGING_ContactRail"))) ++StationRails;
	bStationContactsAvailable = StationRails == 2; // Centre pair; side pairs checked per bay.
	if (!bVehicleContactsCreated)
	{
		for (float Side : {-1.f, 1.f})
		{
			UStaticMeshComponent* Shoe = NewObject<UStaticMeshComponent>(Truck);
			Truck->AddInstanceComponent(Shoe); Shoe->SetupAttachment(Truck->GetRootComponent());
			Shoe->SetStaticMesh(LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube")));
			Shoe->SetMaterial(0, LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/DigitalTwin/FactoryAssets/M_SafetyOrange.M_SafetyOrange")));
			Shoe->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			Shoe->SetRelativeLocation(FVector(0, Side * 30.f, -Truck->BodyCollision->GetScaledBoxExtent().Z + 5.f));
			Shoe->SetRelativeScale3D(FVector(.3f, .08f, .04f)); Shoe->RegisterComponent();
            VehicleContactShoes.Add(Shoe);
		}
		bVehicleContactsCreated = true;
	}
	const FVector Origin = Building.GetCenter();
	const double FrontY = Building.Min.Y + 1300.f;
	// Keep the central +/-6 m vehicle aisle and the east pedestrian walkway clear.
	const double XOffsets[] = {-3700, 2500, 5100};
	const TCHAR* Ids[] = {TEXT("INBOUND"), TEXT("OUTBOUND"), TEXT("CHARGING")};
	const TCHAR* Labels[] = {TEXT("Inbound"), TEXT("Outbound"), TEXT("Charging")};
	const TCHAR* Purposes[] = {TEXT("Six receiving bays, two pallet positions each"), TEXT("Outbound staging"), TEXT("Vehicle charging")};
	const FColor Colors[] = {FColor::Cyan, FColor::Yellow, FColor(100, 160, 255)};
	for (int32 I = 0; I < 3; ++I)
	{
		const FVector C(Origin.X + XOffsets[I], FrontY, Floor);
		FactoryAreas.Add({Ids[I], Labels[I], Purposes[I], FBox(C - FVector(I == 0 ? 3000 : 700, I == 0 ? 900 : 700, 5), C + FVector(I == 0 ? 3000 : 700, I == 0 ? 900 : 700, 350)), Colors[I]});
	}
	FBox Raw = Truck->RackRows[0]; Raw += Truck->RackRows[1]; Raw += Truck->RackRows[2];
	FBox Finished = Truck->RackRows[3]; Finished += Truck->RackRows[4]; Finished += Truck->RackRows[5];
	FactoryAreas.Add({TEXT("RAW"), TEXT("원자재 보관 A~C"), TEXT("원자재 팔레트 선반 보관 / 생산 공급"), Raw, FColor::Cyan});
	FactoryAreas.Add({TEXT("FINISHED"), TEXT("완제품 보관 D~F"), TEXT("완제품 팔레트 선반 보관 / 출고 공급"), Finished, FColor::Yellow});
	// Preserve the complete saved layout, including its numbered cell labels.
	for (TActorIterator<AActor> It(GetWorld()); It; ++It)
	{
		if (It->ActorHasTag(TEXT("FactoryZoneLayout")))
		{
			bAreasBuilt = true;
			return;
		}
	}
	UStaticMesh* Cube = LoadObject<UStaticMesh>(nullptr, TEXT("/Engine/BasicShapes/Cube.Cube"));
	UMaterialInterface* Yellow = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/DigitalTwin/FactoryAssets/M_Yellow.M_Yellow"));
	UMaterialInterface* Steel = LoadObject<UMaterialInterface>(nullptr, TEXT("/Game/DigitalTwin/FactoryAssets/M_Steel.M_Steel"));
	const auto Box = [&](const FVector& Position, const FVector& Size, UMaterialInterface* Material, bool bCollision = false)
	{
		UStaticMeshComponent* Mesh = NewObject<UStaticMeshComponent>(Truck);
		Truck->AddInstanceComponent(Mesh);
		Mesh->SetAbsolute(true, true, true);
		Mesh->SetStaticMesh(Cube);
		if (Material) Mesh->SetMaterial(0, Material);
		Mesh->SetCollisionProfileName(bCollision ? TEXT("BlockAll") : TEXT("NoCollision"));
		Mesh->SetWorldLocation(Position);
		Mesh->SetWorldScale3D(Size / 100.f);
		Mesh->RegisterComponent();
	};
	const auto Sign = [&](const FString& Text, const FVector& Position, const FColor& Color, float Size)
	{
		for (float Yaw : {90.f})
		{
			UTextRenderComponent* TextComponent = NewObject<UTextRenderComponent>(Truck);
			Truck->AddInstanceComponent(TextComponent);
			TextComponent->SetAbsolute(true, true, true);
			TextComponent->SetText(FText::FromString(Text));
			TextComponent->SetWorldSize(Size);
			TextComponent->SetTextRenderColor(Color);
			TextComponent->SetHorizontalAlignment(EHTA_Center);
			TextComponent->SetWorldLocationAndRotation(Position, FRotator(0, Yaw, 0));
			TextComponent->SetCollisionEnabled(ECollisionEnabled::NoCollision);
			TextComponent->RegisterComponent();
		}
	};
	for (int32 I = 0; I < FactoryAreas.Num(); ++I)
	{

		const FFactoryArea& Area = FactoryAreas[I];
		const FVector C = Area.Bounds.GetCenter();
		Sign(I < 3 ? Area.Id : I == 3 ? TEXT("RAW MATERIALS / A-C") : TEXT("FINISHED GOODS / D-F"),
			FVector(C.X, I < 3 ? C.Y - 550 : Area.Bounds.Min.Y - 100, Floor + 200), Area.Color, 48.f);
		if (I >= 3) continue;
		if (I == 0)
		{
			const float LineY = C.Y - 400.f;
			for (float Side : {-1.f, 1.f})
			{
				Box(FVector(C.X, LineY + Side * 300.f, Floor + 1.f), FVector(6000.f, 5.f, 2.f), Yellow);
				Box(FVector(C.X + Side * 3000.f, LineY, Floor + 1.f), FVector(5.f, 600.f, 2.f), Yellow);
			}
		}
		// Two numbered pallet bays; the parking zone uses one wider vehicle bay.
		const int32 BayCount = I == 0 ? 6 : I == 2 ? 1 : 2;
		for (int32 Bay = 0; Bay < BayCount; ++Bay)
		{
			const double X = C.X + (BayCount == 6 ? (Bay - 2.5) * 1000 : BayCount == 1 ? 0 : Bay == 0 ? -300 : 300);
			if (I == 0)
			{
				Sign(FString::Printf(TEXT("INBOUND-%02d"), Bay + 1), FVector(X, C.Y - 550, Floor + 110), Area.Color, 26.f);
				for (int32 Cell = 0; Cell < 2; ++Cell)
				{
					const float CellX = X + (Cell % 2 == 0 ? -250.f : 250.f);
					const float CellY = C.Y - 400.f;
					for (float Side : {-1.f, 1.f})
					{
						Box(FVector(CellX + Side * 85.f, CellY, Floor + 2.f), FVector(5.f, 180.f, 2.f), Yellow);
						Box(FVector(CellX, CellY + Side * 90.f, Floor + 2.f), FVector(170.f, 5.f, 2.f), Yellow);
					}
					Sign(FString::Printf(TEXT("%02d-%02d"), Bay + 1, Cell + 1), FVector(CellX, CellY + 105.f, Floor + 55), Area.Color, 18.f);
				}
				continue;
			}
			if (I == 1)
			{
				const float CellY = C.Y + 100.f;
				for (float Side : {-1.f, 1.f})
				{
					Box(FVector(X + Side * 85.f, CellY, Floor + 2.f), FVector(5.f, 180.f, 2.f), Yellow);
					Box(FVector(X, CellY + Side * 90.f, Floor + 2.f), FVector(170.f, 5.f, 2.f), Yellow);
				}
			}
			Sign(FString::Printf(TEXT("%s-%02d"), *Area.Id, Bay + 1), FVector(X, C.Y + 320, Floor + 70), Area.Color, 24.f);
		}
		// Place equipment along the rear edge, away from the pallet approach.
		if (I == 2) Box(FVector(C.X, C.Y - 500, Floor + 65), FVector(100, 60, 130), Steel, true);
	}
	bAreasBuilt = true;
	UE_LOG(LogTemp, Log, TEXT("Single-floor factory ready: 5 zones, 216 rack slots, central aisle preserved"));
}

bool UForkliftTransportComponent::FindFloorBay(const FString& Id, FVector& Position) const
{
    for (const FFactoryArea& Area : FactoryAreas)
    {
        if (Area.Id == TEXT("INBOUND"))
        {
            for (int32 Bay = 1; Bay <= 6; ++Bay)
                for (int32 Cell = 1; Cell <= 2; ++Cell)
                    if (Id == FString::Printf(TEXT("INBOUND-%02d-%02d"), Bay, Cell))
                    {
                        Position = FVector(Area.Bounds.GetCenter().X + (Bay - 3.5f) * 1000.f + (Cell % 2 ? -250.f : 250.f),
                            Area.Bounds.GetCenter().Y - 400.f, ChargingFloorZ + 1.f);
                        return true;
                    }
        }
        if (Area.Id == TEXT("OUTBOUND"))
            for (int32 Bay = 1; Bay <= 2; ++Bay)
                if (Id == FString::Printf(TEXT("OUTBOUND-%02d"), Bay))
                { Position = FVector(Area.Bounds.GetCenter().X + (Bay == 1 ? -300.f : 300.f), Area.Bounds.GetCenter().Y + 100.f, ChargingFloorZ + 1.f); return true; }
    }
    return false;
}

bool UForkliftTransportComponent::IsFloorBayBlocked(const FVector& Position, const AActor* Ignored) const
{
    FCollisionQueryParams Params(SCENE_QUERY_STAT(TransportFloorBay), false);
    if (Ignored) Params.AddIgnoredActor(Ignored);
    FCollisionObjectQueryParams Objects;
    Objects.AddObjectTypesToQuery(ECC_WorldStatic); Objects.AddObjectTypesToQuery(ECC_WorldDynamic);
    Objects.AddObjectTypesToQuery(ECC_PhysicsBody); Objects.AddObjectTypesToQuery(ECC_Pawn);
    return GetWorld()->OverlapAnyTestByObjectType(Position + FVector(0,0,54), FQuat::Identity, Objects, FCollisionShape::MakeBox(FVector(65,65,52)), Params);
}

void UForkliftTransportComponent::ApplyInbound(const TSharedPtr<FJsonObject>& Command)
{
    const FString Id = Command->GetStringField(TEXT("id"));
    if (CancelledInboundCommands.Contains(Id)) return;
    if (Id == LastInboundCommand) return;
    LastInboundCommand = Id;
    InboundStatus = TEXT("failed");
    const FString Pallet = Command->GetStringField(TEXT("pallet"));
    const FString Bay = Command->GetStringField(TEXT("bay"));
    const double Mass = Command->GetNumberField(TEXT("mass"));
    for (TActorIterator<APallet> It(GetWorld()); It; ++It)
        if (PalletId(*It) == Pallet) { InboundStatus = TEXT("spawned"); InboundMessage = TEXT("이미 생성된 입고 팔레트 확인"); return; }
    FVector Position;
    if (Bay.StartsWith(TEXT("INBOUND-")) && FindFloorBay(Bay, Position) && IsFloorBayBlocked(Position))
    {
        // The departing vehicle may still occupy the bay after the last sync.
        // Keep the command pending and retry instead of spawning through it.
        LastInboundCommand.Reset(); InboundStatus.Reset();
        InboundMessage = TEXT("입고 자리의 차량·화물 이격 대기");
        return;
    }
    if (!Bay.StartsWith(TEXT("INBOUND-")) || !FindFloorBay(Bay, Position) || !FMath::IsFinite(Mass) || Mass < 1 || Mass > 1000)
    { InboundMessage = TEXT("입고 생성 실패: 입고 자리의 팔레트·차량·장애물 또는 무게 확인"); return; }
    const FTransform Transform(FRotator(0,-90,0), Position);
    APallet* Actor = GetWorld()->SpawnActorDeferred<APallet>(APallet::StaticClass(), Transform, nullptr, nullptr, ESpawnActorCollisionHandlingMethod::AlwaysSpawn);
    if (!Actor) { InboundMessage = TEXT("입고 팔레트 생성 실패"); return; }
    Actor->PalletId = FName(*Pallet); Actor->bHasCargo = true; Actor->CargoMassKg = Mass;
    Actor->Tags.Add(TEXT("TransportInbound"));
    Actor->FinishSpawning(Transform);
    InboundStatus = TEXT("spawned"); InboundMessage = Bay + TEXT(" 팔레트 ID 저장 완료 · 연결된 선반의 빈칸으로 자동 입고 대기");
	// The scheduler assigns one vehicle and reserves the destination after the
	// spawn acknowledgement. Starting the player here races that assignment and
	// can send two vehicles to the same pallet.
    UE_LOG(LogTemp,Log,TEXT("Inbound spawned: %s bay=%s cargo=%.1fkg"),*Pallet,*Bay,Mass);
}

void UForkliftTransportComponent::Sync()
{
	AAutomatedForklift* Truck = Forklift.Get();
	// The monitor has one vehicle session. Patrol workers keep their own battery
	// and safety simulation but must not replace the player truck telemetry.
	if (!bServerEnabled || !Truck || bRequestPending || Truck->GetFleetId() > 0) return;
	SetPalletIds();
	Truck->ScanRackRows();
	BuildFactoryAreas();
	if (!JobId.IsEmpty() && !bJobTerminal && bDispatched)
	{
		if (Truck->RackDropPhase != AAutomatedForklift::ERackDropPhase::Idle)
		{
			bSawDrop = true;
			JobStatus = Truck->RackDropPhase == AAutomatedForklift::ERackDropPhase::Withdraw ||
				Truck->RackDropPhase == AAutomatedForklift::ERackDropPhase::Stow ? TEXT("withdrawing") : TEXT("unloading");
		}
		else if (Truck->TransportPhase != AAutomatedForklift::ETransportPhase::None)
        {
            JobStatus = Truck->TransportPhase == AAutomatedForklift::ETransportPhase::BackOut ? TEXT("withdrawing") : TEXT("unloading");
        }
        else if (!Truck->bNavigationActive && Truck->PendingWorkStation == INDEX_NONE)
			FinishJob(false, Truck->NavigationStatus);
		else if (Truck->bNavigationActive) JobStatus = TEXT("moving");
	}
	TSharedRef<FJsonObject> Payload = MakeShared<FJsonObject>();
	Payload->SetStringField(TEXT("session"), Session);
	Payload->SetStringField(TEXT("message"), Truck->NavigationStatus);
	FString Loaded;
	if (Truck->SupportedLoadActors.Num() == 1) Loaded = PalletId(Truck->SupportedLoadActors[0].Get());
	Payload->SetStringField(TEXT("loaded"), Loaded);
	const bool bReady = !Loaded.IsEmpty() && !Truck->IsNavigationActive() && Truck->PendingWorkStation == INDEX_NONE &&
		Truck->TransportPhase == AAutomatedForklift::ETransportPhase::None && !Truck->IsAutoPickupMotionActive() &&
		!bChargeRequested && !IsChargingMotionLocked() && BatteryPercent > LowBatteryPercent && Truck->LiftCm >= 15.f && Truck->LiftCm <= 60.f &&
		Truck->RackDropPhase == AAutomatedForklift::ERackDropPhase::Idle;
	Payload->SetBoolField(TEXT("ready"), bReady);
	Payload->SetStringField(TEXT("charge_ack"), LastChargeCommand);
	Payload->SetStringField(TEXT("battery_test_ack"), LastBatteryTestCommand);
    if (!LastInboundCommand.IsEmpty())
    {
        TSharedRef<FJsonObject> Ack = MakeShared<FJsonObject>();
        Ack->SetStringField(TEXT("id"), LastInboundCommand); Ack->SetStringField(TEXT("status"), InboundStatus); Ack->SetStringField(TEXT("message"), InboundMessage);
        Payload->SetObjectField(TEXT("inbound_ack"), Ack);
    }
	TSharedRef<FJsonObject> Battery = MakeShared<FJsonObject>();
	Battery->SetNumberField(TEXT("percent"), BatteryPercent);
    Battery->SetNumberField(TEXT("simulation_frame_ms"), GetWorld()->GetDeltaSeconds()*1000.f);
#if WITH_EDITOR
    Battery->SetBoolField(TEXT("background_throttle_disabled"), !GetDefault<UEditorPerformanceSettings>()->bThrottleCPUWhenNotForeground);
#else
    Battery->SetBoolField(TEXT("background_throttle_disabled"), true);
#endif
	Battery->SetNumberField(TEXT("travel_speed_cm_s"), FMath::Abs(Truck->CurrentForwardSpeedCmPerSec));
	Battery->SetNumberField(TEXT("world_x_cm"), Truck->GetActorLocation().X);
	Battery->SetNumberField(TEXT("world_y_cm"), Truck->GetActorLocation().Y);
	Battery->SetNumberField(TEXT("world_yaw_deg"), Truck->GetActorRotation().Yaw);
	Battery->SetBoolField(TEXT("docking_active"), Truck->bDockingModeActive);
	Battery->SetNumberField(TEXT("docking_route_index"), Truck->DockingRouteIndex);
	Battery->SetNumberField(TEXT("docking_route_count"), Truck->DockingRoute.Num());
	Battery->SetBoolField(TEXT("test_adjustment_allowed"), !IsChargingMotionLocked());
	Battery->SetStringField(TEXT("test_message"), BatteryTestMessage);
	Battery->SetNumberField(TEXT("distance_to_dock_cm"), FVector::Dist2D(ChargingDock, Truck->GetActorLocation()));
	Battery->SetNumberField(TEXT("dock_lateral_error_cm"), FMath::Abs(Truck->GetActorLocation().X - ChargingDock.X));
	Battery->SetNumberField(TEXT("dock_longitudinal_error_cm"), FMath::Abs(Truck->GetActorLocation().Y - ChargingDock.Y));
	Battery->SetNumberField(TEXT("dock_heading_error_deg"), FMath::Abs(FMath::FindDeltaAngleDegrees(Truck->GetActorRotation().Yaw, -90.f)));
	Battery->SetNumberField(TEXT("low_threshold"), LowBatteryPercent);
	Battery->SetNumberField(TEXT("target"), ChargeTargetPercent);
	const auto ChargeEtaSeconds = [this](float TargetPercent)
	{
		const float Limit = FMath::Clamp(TargetPercent, BatteryPercent, 100.f);
		const float Step = 0.1f;
		float Seconds = 0.f;
		for (float Percent = BatteryPercent; Percent < Limit; Percent += Step)
		{
			const float Next = FMath::Min(Percent + Step, Limit);
			const float Middle = (Percent + Next) * .5f;
			const float Taper = Middle <= 80.f ? 1.f : FMath::Clamp((100.f - Middle) / 20.f, .05f, 1.f);
			Seconds += (Next - Percent) * 36.f * FMath::Max(1.f, BatteryCapacityKWh) /
				(FMath::Max(.01f, ChargePowerKW) * Taper * FMath::Max(1.f, BatteryTimeScale));
		}
		return Seconds;
	};
	Battery->SetNumberField(TEXT("charge_eta_seconds"), ChargeEtaSeconds(ChargeTargetPercent));
	Battery->SetNumberField(TEXT("resume_eta_seconds"), ChargeEtaSeconds(80.f));
	Battery->SetBoolField(TEXT("queued_work_waiting"), bQueuedWorkWaiting);
	Battery->SetNumberField(TEXT("time_scale"), BatteryTimeScale);
	Battery->SetNumberField(TEXT("power_kw"), DeliveredChargePowerKW);
	Battery->SetNumberField(TEXT("current_a"), DeliveredChargePowerKW * 1000.f / 48.f);
	Battery->SetBoolField(TEXT("contacts_connected"), bContactsEngaged);
	Battery->SetBoolField(TEXT("contactor_closed"), bChargeContactorClosed);
	Battery->SetNumberField(TEXT("charging_bay"), ChargingBay + 1);
	Battery->SetBoolField(TEXT("charger_powered"), bChargerPowered);
    Battery->SetBoolField(TEXT("station_contacts_available"), bStationContactsAvailable);
	Battery->SetBoolField(TEXT("bms_allowed"), bBmsChargeAllowed);
	Battery->SetNumberField(TEXT("temperature_c"), BatteryTemperatureC);
	Battery->SetStringField(TEXT("state"), ChargeState);
	Battery->SetStringField(TEXT("message"), ChargeMessage);
	Payload->SetObjectField(TEXT("battery"), Battery);
	TSharedRef<FJsonObject> Simulation = MakeShared<FJsonObject>();
	Simulation->SetNumberField(TEXT("fleet_count"), Truck->GetDeployedFleetSize());
	Simulation->SetStringField(TEXT("fleet_status"), Truck->GetFleetOperationStatus());
	Simulation->SetBoolField(TEXT("emergency_stop"), Truck->IsEmergencyStopActive());
	Simulation->SetStringField(TEXT("safety_status"), Truck->GetSafetyInterlockStatus());
	Simulation->SetStringField(TEXT("camera_status"), Truck->GetAutoPickupStatus());
	Simulation->SetStringField(TEXT("pickup_state"), AAutomatedForklift::AutoPickupStateToString(Truck->GetAutoPickupState()));
	Simulation->SetNumberField(TEXT("camera_frame"), Truck->GetSensorFrameId());
	TArray<TSharedPtr<FJsonValue>> Fleet;
	for (TActorIterator<AAutomatedForklift> It(GetWorld()); It; ++It)
	{
		AAutomatedForklift* Vehicle = *It;
		if (Vehicle->GetFleetId() == INDEX_NONE) continue;
		TSharedRef<FJsonObject> Item = MakeShared<FJsonObject>();
		Item->SetNumberField(TEXT("id"), Vehicle->GetFleetId() + 1);
		Item->SetBoolField(TEXT("player"), Vehicle == Truck);
		Item->SetStringField(TEXT("navigation"), Vehicle->GetNavigationStatus());
		Item->SetStringField(TEXT("safety"), Vehicle->GetSafetyInterlockStatus());
		Item->SetBoolField(TEXT("emergency_stop"), Vehicle->IsEmergencyStopActive());
		Item->SetStringField(TEXT("task"), Vehicle->GetFleetOperationStatus());
		const UForkliftTransportComponent* VehicleTransport = Vehicle->FindComponentByClass<UForkliftTransportComponent>();
		Item->SetStringField(TEXT("charging_state"), VehicleTransport ? VehicleTransport->GetChargingState() : TEXT("unknown"));
        FString VehicleLoad;
        if (Vehicle->SupportedLoadActors.Num() == 1) VehicleLoad = PalletId(Vehicle->SupportedLoadActors[0].Get());
        Item->SetStringField(TEXT("loaded"), VehicleLoad);
		const bool bManualMotion = Vehicle == Truck && (!FMath::IsNearlyZero(Vehicle->DriveInput) || !FMath::IsNearlyZero(Vehicle->SteerInput) || !FMath::IsNearlyZero(Vehicle->LiftInput) || !FMath::IsNearlyZero(Vehicle->ReachInput) || !FMath::IsNearlyZero(Vehicle->SideShiftInput));
		const bool bPlayerNavigation = Vehicle->IsNavigationActive();
		Item->SetBoolField(TEXT("working"), Vehicle->IsNavigationActive() || Vehicle->IsAutoPickupMotionActive() || Vehicle->RackDropPhase != AAutomatedForklift::ERackDropPhase::Idle || Vehicle->TransportPhase != AAutomatedForklift::ETransportPhase::None || bManualMotion);
		Item->SetBoolField(TEXT("available_for_auto_job"), VehicleLoad.IsEmpty() && !Vehicle->IsAutoPickupMotionActive() && !bPlayerNavigation && !bManualMotion && Vehicle->RackDropPhase == AAutomatedForklift::ERackDropPhase::Idle && Vehicle->TransportPhase == AAutomatedForklift::ETransportPhase::None && !Vehicle->IsEmergencyStopActive());
		Item->SetNumberField(TEXT("speed_cm_s"), Vehicle->CurrentForwardSpeedCmPerSec);
		Fleet.Add(MakeShared<FJsonValueObject>(Item));
	}
	Simulation->SetArrayField(TEXT("fleet"), Fleet);
    Simulation->SetStringField(TEXT("fleet_count_message"), FleetCountMessage);
	TArray<TSharedPtr<FJsonValue>> Zones;
	for (TActorIterator<AForkliftSafetyZone> It(GetWorld()); It; ++It)
	{
		TSharedRef<FJsonObject> Zone = MakeShared<FJsonObject>();
		Zone->SetStringField(TEXT("name"), It->GetZoneLabel());
		Zone->SetStringField(TEXT("type"), It->GetZoneType() == EForkliftSafetyZoneType::NoEntry ? TEXT("no_entry") : TEXT("speed_limit"));
		Zone->SetNumberField(TEXT("speed_cm_s"), It->GetMaximumSpeedCmPerSec());
		Zones.Add(MakeShared<FJsonValueObject>(Zone));
	}
	Simulation->SetArrayField(TEXT("safety_zones"), Zones);
	if (const UForkliftSlamComponent* Slam = Truck->FindComponentByClass<UForkliftSlamComponent>())
	{
		TSharedRef<FJsonObject> Map = MakeShared<FJsonObject>();
		Map->SetStringField(TEXT("status"), Slam->GetStatus());
		Map->SetNumberField(TEXT("confidence"), Slam->GetConfidence());
		Map->SetNumberField(TEXT("scans"), Slam->GetScanCount());
		Map->SetNumberField(TEXT("updates"), Slam->GetMapUpdateCount());
		Map->SetNumberField(TEXT("heading"), Truck->GetNavigationMapHeading());
		const FVector2D Pose = Truck->GetNavigationMapPose();
		Map->SetNumberField(TEXT("x_cm"), Pose.X);
		Map->SetNumberField(TEXT("y_cm"), Pose.Y);
		TArray<TSharedPtr<FJsonValue>> Cells;
		const int32 Stride = FMath::Max(1, Slam->GetCells().Num() / 700);
		int32 Index = 0;
		for (const auto& Cell : Slam->GetCells())
		{
			if (++Index % Stride != 0 || Cells.Num() >= 700) continue;
			const FVector2D Position(Cell.Key.X * UForkliftSlamComponent::CellCm, Cell.Key.Y * UForkliftSlamComponent::CellCm);
			if (FVector2D::Distance(Position, Pose) > 1500.f) continue;
			TSharedRef<FJsonObject> Point = MakeShared<FJsonObject>();
			Point->SetNumberField(TEXT("x"), Position.X - Pose.X);
			Point->SetNumberField(TEXT("y"), Position.Y - Pose.Y);
			Point->SetNumberField(TEXT("v"), Cell.Value);
			Cells.Add(MakeShared<FJsonValueObject>(Point));
		}
		Map->SetArrayField(TEXT("cells"), Cells);
		Simulation->SetObjectField(TEXT("slam"), Map);
	}
	Payload->SetObjectField(TEXT("simulation"), Simulation);


	TArray<AActor*> Pallets;
	for (TActorIterator<APallet> It(GetWorld()); It; ++It) Pallets.Add(*It);
	for (TActorIterator<AWoodPallet> It(GetWorld()); It; ++It)
		if (!It->IsPlacementPreview()) Pallets.Add(*It);
	TMap<AActor*, FString> Locations;
	TArray<TSharedPtr<FJsonValue>> Slots;
	for (int32 Row = 0; Row < AAutomatedForklift::WorkStationCount; ++Row)
		for (int32 Slot = 0; Slot < AAutomatedForklift::RackSlotCount; ++Slot)
		{
			const int32 Tier = Slot / AAutomatedForklift::RackBayCount;
			const int32 Bay = Slot % AAutomatedForklift::RackBayCount;
			const TOptional<FBox>& Deck = Tier == 0 ? Truck->RackBayDecks[Row][Bay] : Truck->RackUpperDecks[Row][Bay][Tier - 1];
			if (!Deck.IsSet()) continue;
			const FString SlotId = FString::Printf(TEXT("%c-%02d"), TCHAR('A' + Row), Slot + 1);
			FString Occupant;
			for (AActor* Pallet : Pallets)
			{
				if (Truck->IsSupportedPallet(Pallet)) continue;
				const FVector P = Pallet->GetActorLocation();
				if (P.X >= Deck->Min.X && P.X <= Deck->Max.X && P.Y >= Deck->Min.Y && P.Y <= Deck->Max.Y &&
					P.Z >= Deck->Max.Z - 5.f && P.Z <= Deck->Max.Z + 20.f)
				{
					Occupant = PalletId(Pallet);
					Locations.Add(Pallet, SlotId);
				}
			}
			TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
			Entry->SetStringField(TEXT("id"), SlotId);
			Entry->SetBoolField(TEXT("occupied"), !Occupant.IsEmpty());
			Entry->SetStringField(TEXT("pallet"), Occupant);
			Slots.Add(MakeShared<FJsonValueObject>(Entry));
		}
    for (const TCHAR* AreaId : {TEXT("INBOUND"), TEXT("OUTBOUND")})
        for (int32 Bay = 1; Bay <= (FString(AreaId) == TEXT("INBOUND") ? 6 : 2); ++Bay)
        for (int32 Cell = 1; Cell <= (FString(AreaId) == TEXT("INBOUND") ? 2 : 1); ++Cell)
        {
            const FString Id = FString(AreaId) == TEXT("INBOUND")
                ? FString::Printf(TEXT("INBOUND-%02d-%02d"), Bay, Cell)
                : FString::Printf(TEXT("OUTBOUND-%02d"), Bay);
            FVector Position; if (!FindFloorBay(Id, Position)) continue;
            FString Occupant;
            for (AActor* Pallet : Pallets)
            {
                if (Truck->IsSupportedPallet(Pallet)) continue;
                const FVector P = Pallet->GetActorLocation();
                if (FMath::Abs(P.X-Position.X) <= (FString(AreaId) == TEXT("INBOUND") ? 85.f : 140.f) && FMath::Abs(P.Y-Position.Y) <= (FString(AreaId) == TEXT("INBOUND") ? 90.f : 180.f) && FMath::Abs(P.Z-Position.Z) <= 20)
                { Occupant=PalletId(Pallet); Locations.Add(Pallet,Id); }
            }
            TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
            Entry->SetStringField(TEXT("id"),Id); Entry->SetStringField(TEXT("kind"),FString(AreaId).ToLower());
            Entry->SetBoolField(TEXT("occupied"),!Occupant.IsEmpty()); Entry->SetBoolField(TEXT("blocked"),IsFloorBayBlocked(Position)); Entry->SetStringField(TEXT("pallet"),Occupant);
            Slots.Add(MakeShared<FJsonValueObject>(Entry));
        }
	Payload->SetArrayField(TEXT("slots"), Slots);
	TArray<TSharedPtr<FJsonValue>> Areas;
	for (const FFactoryArea& Area : FactoryAreas)
	{
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("id"), Area.Id);
		Entry->SetStringField(TEXT("name"), Area.Label);
		Entry->SetStringField(TEXT("purpose"), Area.Purpose);
		Entry->SetStringField(TEXT("color"), TEXT("#") + Area.Color.ToHex().Left(6));
		Entry->SetNumberField(TEXT("minX"), Area.Bounds.Min.X);
		Entry->SetNumberField(TEXT("minY"), Area.Bounds.Min.Y);
		Entry->SetNumberField(TEXT("maxX"), Area.Bounds.Max.X);
		Entry->SetNumberField(TEXT("maxY"), Area.Bounds.Max.Y);
		Areas.Add(MakeShared<FJsonValueObject>(Entry));
	}
	Payload->SetArrayField(TEXT("areas"), Areas);
	TArray<TSharedPtr<FJsonValue>> Inventory;
	for (AActor* Pallet : Pallets)
	{
		TSharedRef<FJsonObject> Entry = MakeShared<FJsonObject>();
		Entry->SetStringField(TEXT("id"), PalletId(Pallet));
        if (const APallet* Standard = Cast<APallet>(Pallet)) { Entry->SetBoolField(TEXT("has_cargo"), Standard->bHasCargo); Entry->SetNumberField(TEXT("mass_kg"), Standard->GetConfiguredMassKg()); }
		Entry->SetStringField(TEXT("location"), Truck->IsSupportedPallet(Pallet) ? TEXT("지게차 적재") :
			Locations.Contains(Pallet) ? Locations[Pallet] + (Locations[Pallet].StartsWith(TEXT("INBOUND")) ? TEXT(" / 입고 대기") : Locations[Pallet].StartsWith(TEXT("OUTBOUND")) ? TEXT(" / 출고 대기") : Locations[Pallet][0] <= TCHAR('C') ? TEXT(" / 원자재 보관") : TEXT(" / 완제품 보관")) : FindFactoryArea(Pallet->GetActorLocation()));
		Inventory.Add(MakeShared<FJsonValueObject>(Entry));
	}
	Payload->SetArrayField(TEXT("pallets"), Inventory);
    if (!FleetCountAck.IsEmpty()) Payload->SetStringField(TEXT("fleet_count_ack"), FleetCountAck);
    if (!VehicleResetAck.IsEmpty()) Payload->SetStringField(TEXT("vehicle_reset_ack"), VehicleResetAck);
    if (!InboundCancelAck.IsEmpty()) Payload->SetStringField(TEXT("inbound_cancel_ack"), InboundCancelAck);
    if (!ControlAck.IsEmpty()) Payload->SetStringField(TEXT("control_ack"), ControlAck);
    TArray<TSharedPtr<FJsonValue>> AutoReports;
    for (const TPair<FString, FAutoTransportJob>& Pair : AutoJobs)
    {
        const FAutoTransportJob& Work = Pair.Value;
        TSharedRef<FJsonObject> Report = MakeShared<FJsonObject>();
        Report->SetStringField(TEXT("id"), Work.Id);
        Report->SetStringField(TEXT("status"), Work.Status);
        Report->SetStringField(TEXT("message"), Work.Message);
        AutoReports.Add(MakeShared<FJsonValueObject>(Report));
    }
    Payload->SetArrayField(TEXT("auto_reports"), AutoReports);
	if (!JobId.IsEmpty())
	{
		TSharedRef<FJsonObject> Report = MakeShared<FJsonObject>();
		Report->SetStringField(TEXT("id"), JobId);
		Report->SetStringField(TEXT("status"), JobStatus);
		Report->SetStringField(TEXT("message"), bJobTerminal ? JobMessage : Truck->NavigationStatus);
		Payload->SetObjectField(TEXT("report"), Report);
	}
	FString Body;
	FJsonSerializer::Serialize(Payload, TJsonWriterFactory<>::Create(&Body));
	auto Request = FHttpModule::Get().CreateRequest();
	Request->SetURL(ServerUrl + TEXT("/api/sync"));
	Request->SetVerb(TEXT("POST"));
	Request->SetHeader(TEXT("Content-Type"), TEXT("application/json"));
	Request->SetContentAsString(Body);
	Request->SetTimeout(2.f);
	bRequestPending = true;
	Request->OnProcessRequestComplete().BindWeakLambda(this,
		[this](FHttpRequestPtr, FHttpResponsePtr Response, bool bSucceeded)
		{
			bRequestPending = false;
			if (!bSucceeded || !Response.IsValid() || Response->GetResponseCode() != 200)
			{
				ConnectionStatus = TEXT("운반 서버 연결 대기 / 끊김");
                for (TPair<FString, FAutoTransportJob>& Pair : AutoJobs)
                {
                    FAutoTransportJob& Work = Pair.Value;
                    if (!Work.bTerminal)
                    {
                        if (AAutomatedForklift* Vehicle = Work.Vehicle.Get()) Vehicle->StopFleetWork();
                        Work.bTerminal = true; Work.Status = TEXT("failed");
                        Work.Message = TEXT("운반 서버 연결 끊김: 자동 작업 중단");
                    }
                }
				if (Forklift.IsValid() && !JobId.IsEmpty() && !bJobTerminal)
				{
					Forklift->StopNavigation();
					Forklift->DriveInput = Forklift->SteerInput = Forklift->LiftInput = Forklift->ReachInput = 0.f;
					Forklift->TargetForwardSpeedCmPerSec = Forklift->CurrentForwardSpeedCmPerSec = Forklift->CurrentYawRateDegPerSec = 0.f;
					FinishJob(false, TEXT("운반 서버 연결 끊김: 작업 중단"));
				}
				return;
			}
			TSharedPtr<FJsonObject> Result;
			if (FJsonSerializer::Deserialize(TJsonReaderFactory<>::Create(Response->GetContentAsString()), Result))
				ApplyResponse(Result);
		});
	if (!Request->ProcessRequest())
	{
		bRequestPending = false;
		if (!JobId.IsEmpty() && !bJobTerminal)
		{
			Truck->StopNavigation();
			Truck->DriveInput = Truck->SteerInput = Truck->LiftInput = Truck->ReachInput = 0.f;
			FinishJob(false, TEXT("운반 서버 요청 시작 실패"));
		}
	}
}

void UForkliftTransportComponent::ApplyResponse(const TSharedPtr<FJsonObject>& Response)
{
	AAutomatedForklift* Truck = Forklift.Get();
	if (!Truck || !Response.IsValid()) return;
	ConnectionStatus = TEXT("운반 서버 연결됨 · ") + ServerUrl;
	Response->TryGetBoolField(TEXT("queued_work_waiting"), bQueuedWorkWaiting);
    const TSharedPtr<FJsonObject>* FleetCommand = nullptr;
    if (Response->TryGetObjectField(TEXT("fleet_count_command"), FleetCommand) && FleetCommand && FleetCommand->IsValid())
    {
        const FString CommandId = (*FleetCommand)->GetStringField(TEXT("id"));
        if (CommandId != LastFleetCountCommand)
        {
            LastFleetCountCommand = CommandId;
            FleetCountAck = CommandId;
            for (TActorIterator<AForkliftFleetManager> It(GetWorld()); It; ++It)
            {
                FString Result;
                if (!It->SetTotalVehicleCount(Truck, (*FleetCommand)->GetIntegerField(TEXT("total")), Result))
                    FleetCountMessage = TEXT("차량 수 변경 실패: ") + Result;
                else FleetCountMessage = Result;
                break;
            }
        }
    }
    const TSharedPtr<FJsonObject>* ResetCommand = nullptr;
    if (Response->TryGetObjectField(TEXT("vehicle_reset"), ResetCommand) && ResetCommand && ResetCommand->IsValid())
    {
        const FString Id = (*ResetCommand)->GetStringField(TEXT("id"));
        const int32 VehicleId = (*ResetCommand)->GetIntegerField(TEXT("vehicle_id"));
        bool bReturnHome = false;
        (*ResetCommand)->TryGetBoolField(TEXT("return_home"), bReturnHome);
        if (Id != VehicleResetAck)
            for (TActorIterator<AAutomatedForklift> It(GetWorld()); It; ++It)
                if (It->GetFleetId() + 1 == VehicleId && !It->HasSupportedPallet() &&
                    !It->IsEmergencyStopActive() && FMath::Abs(It->GetCurrentForwardSpeedCmPerSec()) <= 1.f)
                {
                    It->StopFleetWork();
                    bool bResetReady = !bReturnHome;
                    if (bReturnHome)
                    {
                        FVector Home;
                        for (TActorIterator<AForkliftFleetManager> Manager(GetWorld()); Manager; ++Manager)
                            if (Manager->GetParkingPosition(VehicleId - 1, Home))
                            {
                                if (FVector::Dist2D(It->GetActorLocation(), Home) < 20.f) bResetReady = true;
                                else { It->GoToServicePoint(Home); bResetReady = It->IsNavigationActive(); }
                                break;
                            }
                    }
                    if (bResetReady)
                    {
                        VehicleResetAck = Id;
                        UE_LOG(LogTemp, Warning, TEXT("[TRANSPORT_RESET] vehicle=%d reset accepted returnHome=%d"), VehicleId, bReturnHome);
                    }
                    break;
                }
    }
    ApplyAutoJobs(Response);
    const TSharedPtr<FJsonObject>* Control = nullptr;
    if (Response->TryGetObjectField(TEXT("control_command"), Control) && Control && Control->IsValid())
    {
        const FString Id = (*Control)->GetStringField(TEXT("id"));
        if (Id != LastControlCommand)
        {
            LastControlCommand = ControlAck = Id;
            const FString Action = (*Control)->GetStringField(TEXT("action"));
            if (Action == TEXT("patrol")) Truck->ToggleNavigation();
            else if (Action == TEXT("pickup")) Truck->ToggleAutoPickup();
            else if (Action == TEXT("map")) Truck->ToggleSelectionMapInput();
            else if (Action == TEXT("fleet")) Truck->ToggleFleetOperation();
        }
    }
    const TSharedPtr<FJsonObject>* InboundCancel = nullptr;
    if (Response->TryGetObjectField(TEXT("inbound_cancel"), InboundCancel) && InboundCancel && InboundCancel->IsValid())
    {
        const FString CancelId = (*InboundCancel)->GetStringField(TEXT("id"));
        const FString CancelPallet = (*InboundCancel)->GetStringField(TEXT("pallet"));
        double RemovePhysical = 0;
        (*InboundCancel)->TryGetNumberField(TEXT("remove_physical"), RemovePhysical);
        bool bRemoved = true;
        if (RemovePhysical > 0)
        {
            for (TActorIterator<APallet> It(GetWorld()); It; ++It)
            {
                APallet* Pallet = *It;
                if (PalletId(Pallet) != CancelPallet) continue;
                bool bSupported = false;
                for (TActorIterator<AAutomatedForklift> Vehicle(GetWorld()); Vehicle; ++Vehicle)
                    bSupported |= Vehicle->IsSupportedPallet(Pallet);
                if (!Pallet->ActorHasTag(TEXT("TransportInbound")) || bSupported)
                    bRemoved = false;
                else
                    bRemoved = Pallet->Destroy();
                break;
            }
        }
        if (bRemoved)
        {
            InboundCancelAck = CancelId;
            CancelledInboundCommands.Add(CancelId);
        }
    }
    const TSharedPtr<FJsonObject>* Inbound = nullptr;
    if (Response->TryGetObjectField(TEXT("inbound_command"), Inbound) && Inbound && Inbound->IsValid()) ApplyInbound(*Inbound);
	const TSharedPtr<FJsonObject>* BatteryTest = nullptr;
	if (Response->TryGetObjectField(TEXT("battery_test_command"), BatteryTest) && BatteryTest && BatteryTest->IsValid())
	{
		FString Id;
		double Percent = 0;
		if ((*BatteryTest)->TryGetStringField(TEXT("id"), Id) && Id != LastBatteryTestCommand && (*BatteryTest)->TryGetNumberField(TEXT("percent"), Percent))
		{
			LastBatteryTestCommand = Id;
			SetBatteryForTest(static_cast<float>(Percent));
		}
	}
	const TSharedPtr<FJsonObject>* ChargingCommand = nullptr;
	if (Response->TryGetObjectField(TEXT("charging_command"), ChargingCommand) && ChargingCommand && ChargingCommand->IsValid())
	{
		const FString CommandId = (*ChargingCommand)->GetStringField(TEXT("id"));
		if (CommandId != LastChargeCommand)
		{
			LastChargeCommand = CommandId;
			RequestCharging((*ChargingCommand)->GetStringField(TEXT("action")) == TEXT("cancel"));
		}
	}
	FString Ack;
	if (bJobTerminal && Response->TryGetStringField(TEXT("ack"), Ack) && Ack == JobId)
	{
		JobId.Reset();
		bJobTerminal = bDispatched = bSawDrop = false;
	}
	const TSharedPtr<FJsonObject>* Job = nullptr;
	if (!Response->TryGetObjectField(TEXT("job"), Job) || !Job || !Job->IsValid())
	{
		if (!JobId.IsEmpty() && !bJobTerminal)
		{
			Truck->StopNavigation();
			Truck->DriveInput = Truck->SteerInput = Truck->LiftInput = Truck->ReachInput = 0.f;
			FinishJob(false, TEXT("서버 작업 배정 해제: 현장 확인 필요"));
		}
		return;
	}
	const FString Id = (*Job)->GetStringField(TEXT("id"));
	if (!JobId.IsEmpty() && Id != JobId) return;
	double ManualPriority = 0.0, ManualCreated = 0.0, ManualOrder = 0.0;
	if ((*Job)->TryGetNumberField(TEXT("priority"), ManualPriority) && (*Job)->TryGetNumberField(TEXT("created"), ManualCreated))
	{
		(*Job)->TryGetNumberField(TEXT("enqueue_order"), ManualOrder);
		Truck->SetFleetTaskRank(Id, static_cast<int32>(ManualPriority), ManualCreated, static_cast<int64>(ManualOrder));
	}
	if ((*Job)->GetIntegerField(TEXT("cancel_requested")) != 0)
	{
		JobId = Id;
		Truck->StopNavigation();
		Truck->DriveInput = Truck->SteerInput = Truck->LiftInput = Truck->ReachInput = 0.f;
		FinishJob(false, TEXT("작업 화면에서 취소 요청"));
		JobStatus = TEXT("cancelled");
		return;
	}
	if (bDispatched) return;
	const FString Pallet = (*Job)->GetStringField(TEXT("pallet"));
	const FString Destination = (*Job)->GetStringField(TEXT("destination"));
	JobId = Id;
	JobPallet = Pallet;
    JobDestination = Destination;
	JobStatus = TEXT("assigned");
	if (Truck->SupportedLoadActors.Num() != 1 || PalletId(Truck->SupportedLoadActors[0].Get()) != Pallet ||
		(!Destination.StartsWith(TEXT("OUTBOUND-")) && (Destination.Len() != 4 || Destination[1] != TCHAR('-'))) ||
		Truck->IsNavigationActive() || Truck->PendingWorkStation != INDEX_NONE ||
		Truck->RackDropPhase != AAutomatedForklift::ERackDropPhase::Idle ||
		Truck->TransportPhase != AAutomatedForklift::ETransportPhase::None ||
		bChargeRequested || IsChargingMotionLocked() || BatteryPercent <= LowBatteryPercent || Truck->IsAutoPickupMotionActive() || Truck->LiftCm < 15.f || Truck->LiftCm > 60.f)
	{
		FinishJob(false, TEXT("배정 팔레트 또는 목적지 확인 실패"));
		return;
	}
    if (Destination.StartsWith(TEXT("OUTBOUND-")))
    {
        FVector Position;
        if (!FindFloorBay(Destination, Position) || IsFloorBayBlocked(Position, Truck->SupportedLoadActors[0].Get()))
        { FinishJob(false, TEXT("출고 자리 장애물 또는 팔레트 확인 필요")); return; }
        const FVector LoadOffset = Truck->GetActorTransform().InverseTransformPosition(Truck->SupportedLoadActors[0]->GetActorLocation());
        FVector Goal = Position - FRotator(0,-90,0).RotateVector(FVector(LoadOffset.X,LoadOffset.Y,0));
        Goal.Z = Truck->GetActorLocation().Z;
        bDispatched = true; bSawDrop = false;
        Truck->GoToServicePoint(Goal, true);
        if (!Truck->IsNavigationActive()) FinishJob(false, Truck->NavigationStatus);
        else JobStatus = TEXT("moving");
        return;
    }
	const int32 Row = Destination[0] - TCHAR('A');
	const int32 Slot = FCString::Atoi(*Destination.Mid(2)) - 1;
	if (Row < 0 || Row >= 6 || Slot < 0 || Slot >= 36)
	{
		FinishJob(false, TEXT("목적지 번호 범위 오류"));
		return;
	}
	bDispatched = true;
	bSawDrop = false;
	Truck->GoToStation(Row, Slot);
	JobStatus = TEXT("moving");
	UE_LOG(LogTemp, Log, TEXT("Transport job assigned: %s pallet=%s destination=%s"), *Id, *Pallet, *Destination);
}


void UForkliftTransportComponent::ApplyAutoJobs(const TSharedPtr<FJsonObject>& Response)
{
    const TArray<TSharedPtr<FJsonValue>>* Acks = nullptr;
    if (Response->TryGetArrayField(TEXT("auto_ack"), Acks))
        for (const TSharedPtr<FJsonValue>& Value : *Acks)
        {
            const FString Id = Value->AsString();
            if (FAutoTransportJob* Work = AutoJobs.Find(Id))
                if (AAutomatedForklift* Vehicle = Work->Vehicle.Get()) Vehicle->ClearFleetTaskRank(Id);
            AutoJobs.Remove(Id);
        }
    const TArray<TSharedPtr<FJsonValue>>* Jobs = nullptr;
    if (!Response->TryGetArrayField(TEXT("auto_jobs"), Jobs)) return;
    TSet<FString> Seen;
    for (const TSharedPtr<FJsonValue>& Value : *Jobs)
    {
        const TSharedPtr<FJsonObject> Job = Value->AsObject();
        if (!Job.IsValid()) continue;
        const FString Id = Job->GetStringField(TEXT("id"));
        Seen.Add(Id);
        FAutoTransportJob* Existing = AutoJobs.Find(Id);
        if (!Existing)
        {
            FAutoTransportJob Work;
            Work.Id = Id;
            Work.Pallet = Job->GetStringField(TEXT("pallet"));
            Work.Source = Job->GetStringField(TEXT("source"));
            Work.Destination = Job->GetStringField(TEXT("destination"));
            Work.StageStarted = GetWorld()->GetTimeSeconds();
            const int32 VehicleId = Job->GetIntegerField(TEXT("vehicle_id"));
            for (TActorIterator<AAutomatedForklift> It(GetWorld()); It; ++It)
                if (It->GetFleetId() + 1 == VehicleId) { Work.Vehicle = *It; break; }
            for (TActorIterator<APallet> It(GetWorld()); It; ++It)
                if (PalletId(*It) == Work.Pallet) { Work.Target = *It; break; }
            if (!Work.Target.IsValid())
                for (TActorIterator<AWoodPallet> It(GetWorld()); It; ++It)
                    if (PalletId(*It) == Work.Pallet) { Work.Target = *It; break; }
            if (Job->GetStringField(TEXT("status")) == TEXT("resuming_loaded"))
            {
                AAutomatedForklift* Vehicle = Work.Vehicle.Get();
                if (!Vehicle || !Work.Target.IsValid() || !Vehicle->IsSupportedPallet(Work.Target.Get()))
                {
                    Work.Status = TEXT("failed"); Work.Message = TEXT("재시도 중 원래 팔레트의 실제 지지를 확인할 수 없음"); Work.bTerminal = true;
                }
                else if (Work.Destination.StartsWith(TEXT("OUTBOUND-")))
                {
                    Work.Status = TEXT("preparing_outbound");
                    Vehicle->bTransportHeightAdjusted = false;
                    const bool bNearRack = FVector::Dist2D(Vehicle->GetActorLocation(), Vehicle->AutoInsertionStartLocation) < 300.f;
                    Vehicle->TransportPhase = bNearRack ? AAutomatedForklift::ETransportPhase::PickupWithdraw : AAutomatedForklift::ETransportPhase::Raise;
                    Vehicle->TransportPhaseElapsed = 0.f;
                    Vehicle->TransportBackOutStart = Vehicle->GetActorLocation();
                    Vehicle->TransportBackOutTargetCm = 220.f;
                    Work.Message = TEXT("적재 화물 확인: 출고 운반 재시도");
                }
                else
                {
                    const int32 Row = Work.Destination.IsEmpty() ? INDEX_NONE : Work.Destination[0] - TCHAR('A');
                    const int32 Slot = FCString::Atoi(*Work.Destination.Mid(2)) - 1;
                    if (Row < 0 || Row >= 6 || Slot < 0 || Slot >= 36)
                    { Work.Status = TEXT("failed"); Work.Message = TEXT("재시도 목적지 오류"); Work.bTerminal = true; }
                    else { Vehicle->GoToStation(Row, Slot); Work.Status = TEXT("moving"); Work.Message = TEXT("적재 화물 확인: 목적지 이동 재시도"); }
                }
            }
            if (Job->GetStringField(TEXT("status")) == TEXT("preparing_outbound"))
            {
                AAutomatedForklift* Vehicle = Work.Vehicle.Get();
                if (Vehicle && Work.Target.IsValid() && Vehicle->IsSupportedPallet(Work.Target.Get()))
                {
                    Work.Status = TEXT("preparing_outbound");
                    Vehicle->bTransportHeightAdjusted = false;
                    Vehicle->TransportPhase = AAutomatedForklift::ETransportPhase::Raise;
                    Vehicle->TransportPhaseElapsed = 0.f;
                    Work.Message = TEXT("적재 팔레트 확인: 출고 이동 재개 준비");
                }
                else { Work.Status = TEXT("failed"); Work.Message = TEXT("적재 팔레트 지지를 확인할 수 없어 재개 중단"); Work.bTerminal = true; }
            }
            AutoJobs.Add(Id, MoveTemp(Work));
            Existing = AutoJobs.Find(Id);
        }
        if (Job->GetIntegerField(TEXT("cancel_requested")) != 0 && Existing && !Existing->bTerminal)
        {
            if (AAutomatedForklift* Vehicle = Existing->Vehicle.Get()) Vehicle->StopFleetWork();
            Existing->Status = TEXT("cancelled");
            Existing->Message = TEXT("모니터에서 자동 운반 취소");
            Existing->bTerminal = true;
        }
        if (Existing && !Existing->bTerminal)
        {
            double Priority = 0.0, Created = 0.0, EnqueueOrder = 0.0;
            if (Job->TryGetNumberField(TEXT("priority"), Priority) && Job->TryGetNumberField(TEXT("created"), Created))
            {
                Job->TryGetNumberField(TEXT("enqueue_order"), EnqueueOrder);
                if (AAutomatedForklift* Vehicle = Existing->Vehicle.Get())
                    Vehicle->SetFleetTaskRank(Id, static_cast<int32>(Priority), Created, static_cast<int64>(EnqueueOrder));
            }
            double PauseValue = 0.0;
            Job->TryGetNumberField(TEXT("pause_requested"), PauseValue);
            const bool bPause = PauseValue != 0.0;
            if (bPause && !Existing->bPaused)
            {
                if (AAutomatedForklift* Vehicle = Existing->Vehicle.Get()) Vehicle->StopFleetWork();
                Existing->bPaused = true;
                Existing->Message = TEXT("모니터에서 작업 일시 중단");
            }
            else if (!bPause && Existing->bPaused)
            {
                Existing->bPaused = false;
                Existing->StageStarted = GetWorld()->GetTimeSeconds();
                AAutomatedForklift* Vehicle = Existing->Vehicle.Get();
                if (Vehicle && Vehicle->HasSupportedPallet() && Existing->Target.IsValid())
                {
                    if (Existing->Destination.StartsWith(TEXT("OUTBOUND-")))
                    {
                        FVector Position;
                        if (FindFloorBay(Existing->Destination, Position))
                        {
                            Existing->Status = TEXT("preparing_outbound");
                            Vehicle->bTransportHeightAdjusted = false;
                            const bool bStillAtRack = FVector::Dist2D(Vehicle->GetActorLocation(), Vehicle->AutoInsertionStartLocation) < 300.f;
                            Vehicle->TransportPhase = bStillAtRack ? AAutomatedForklift::ETransportPhase::PickupWithdraw : AAutomatedForklift::ETransportPhase::Raise;
                            Vehicle->TransportPhaseElapsed = 0.f;
                            Vehicle->TransportBackOutStart = Vehicle->GetActorLocation();
                            Vehicle->TransportBackOutTargetCm = 220.f;
                            Existing->Message = TEXT("출고 재개: 포크를 운반 높이로 내리는 중");
                        }
                    }
                    else
                    {
                        const int32 Row = Existing->Destination[0] - TCHAR('A');
                        const int32 Slot = FCString::Atoi(*Existing->Destination.Mid(2)) - 1;
                        if (Row >= 0 && Row < 6 && Slot >= 0 && Slot < 36) Vehicle->GoToStation(Row, Slot);
                        Existing->Status = TEXT("moving");
                        Existing->Message = TEXT("일시 중단된 목적지 주행 재개");
                    }
                }
                else
                {
                    Existing->Status = TEXT("assigned");
                    Existing->bStartedPickup = false;
                    Existing->Message = TEXT("출발 팔레트 접근 재개");
                }
            }
        }
    }
    for (TPair<FString, FAutoTransportJob>& Pair : AutoJobs)
    {
        FAutoTransportJob& Work = Pair.Value;
        if (!Seen.Contains(Work.Id) && !Work.bTerminal)
        {
            if (AAutomatedForklift* Vehicle = Work.Vehicle.Get()) { Vehicle->ClearFleetTaskRank(Work.Id); Vehicle->StopFleetWork(); }
            Work.Status = TEXT("failed"); Work.Message = TEXT("서버 작업 배정 해제"); Work.bTerminal = true;
        }
    }
}

void UForkliftTransportComponent::UpdateAutoJobs()
{
    if (!GetWorld()) return;
    const float Now = GetWorld()->GetTimeSeconds();
    for (TPair<FString, FAutoTransportJob>& Pair : AutoJobs)
    {
        FAutoTransportJob& Work = Pair.Value;
        if (Work.bTerminal || Work.bPaused) continue;
        AAutomatedForklift* Vehicle = Work.Vehicle.Get();
        AActor* Target = Work.Target.Get();
        auto Fail = [&Work, Vehicle](const FString& Reason)
        {
            if (Vehicle) Vehicle->StopFleetWork();
            Work.Status = TEXT("failed"); Work.Message = Reason; Work.bTerminal = true;
        };
        if (!Vehicle || !Target) { Fail(TEXT("배정 차량 또는 출발 팔레트를 찾을 수 없습니다")); continue; }
        // A charge-pad-to-inbound pickup crosses the full factory floor.
        // Keep the local no-progress/recovery checks in navigation, but do not
        // cancel a progressing inbound job at the old four-minute blanket limit.
        // Allow the navigation controller's bounded recovery attempts to run
        // before the transport layer declares the whole move failed.
        const float StageTimeoutSeconds = Work.Status == TEXT("moving") ? 600.f :
            (Work.Source.StartsWith(TEXT("INBOUND-")) && Work.Status == TEXT("picking") ? 420.f : 240.f);
        if (Now - Work.StageStarted > StageTimeoutSeconds) { Fail(TEXT("자동 운반 단계 시간 초과: ") + Vehicle->GetNavigationStatus()); continue; }
        if (Vehicle->IsEmergencyStopActive()) { Fail(TEXT("비상 정지 상태: 작업 중단")); continue; }
        if (Work.Status == TEXT("assigned"))
        {
            if (Vehicle->HasSupportedPallet()) { Fail(TEXT("배정 차량에 이미 팔레트가 있습니다")); continue; }
            if (Vehicle == Forklift.Get() && !JobId.IsEmpty() && !bJobTerminal) continue;
            // Keep the route started when the inbound pallet was spawned.
            const bool bAlreadyApproachingInbound = Work.Source.StartsWith(TEXT("INBOUND-")) &&
				Vehicle->IsNavigationActive() && Vehicle->bNavigationPickupTask && Vehicle->NavigationPickupTarget.Get() == Target;
			if (bAlreadyApproachingInbound)
			{
				Work.Status = TEXT("picking");
				Work.bStartedPickup = true;
				Work.Message = Vehicle->GetNavigationStatus();
				Work.StageStarted = Now;
				continue;
			}
			// Fleet patrol is optional; stop it before taking the explicit job.
			if (Vehicle->IsNavigationActive()) Vehicle->StopNavigation();
            const int32 Row = Work.Source.IsEmpty() ? INDEX_NONE : Work.Source[0] - TCHAR('A');
            const int32 Slot = FCString::Atoi(*Work.Source.Mid(2)) - 1;
            if (Work.Source.StartsWith(TEXT("INBOUND-")))
            {
                const auto* Slam = Vehicle->FindComponentByClass<UForkliftSlamComponent>();
                if (!Slam || !Slam->IsTrackingFresh(Now))
                {
                    Work.Message = TEXT("입고 운반 준비: 안정적인 LiDAR / SLAM 추적 대기");
                    continue;
                }
                if (!Vehicle->StartNavigationToSelectedPallet(Target, true))
                { Fail(TEXT("Inbound pickup could not start: ") + Vehicle->GetNavigationStatus()); continue; }
                Work.Status = TEXT("picking");
                Work.bStartedPickup = true;
                Work.Message = TEXT("Navigating to inbound pallet");
                Work.StageStarted = Now;
                continue;
            }
            if (Work.Source.Len() != 4 || Row < 0 || Row >= 6 || Slot < 0 || Slot >= 36)
            { Fail(TEXT("출발 선반 번호 오류")); continue; }
            // Approach the pallet's run-up point directly. The generic shelf
            // arrival is too close to turn safely before an empty-truck pickup.
            const auto* PickupSlam = Vehicle->FindComponentByClass<UForkliftSlamComponent>();
            if (!PickupSlam || !PickupSlam->IsTrackingFresh(Now))
            { Work.Message = TEXT("출고 준비: LiDAR / SLAM 추적 대기"); continue; }
            if (Now < Work.NextPickupRouteAttempt) continue;
            Work.NextPickupRouteAttempt = Now + 3.f;
            if (!Vehicle->StartNavigationToSelectedPallet(Target, true))
            { Work.Message = TEXT("출고 접근 경로 재확인: ") + Vehicle->GetNavigationStatus(); continue; }
            Work.Status = TEXT("picking");
            Work.bStartedPickup = true;
            Work.Message = TEXT("출고 선반 중앙 준비 지점으로 이동 중");
            Work.StageStarted = Now;
            continue;
        }
        if (Work.Status == TEXT("picking"))
        {
            if (!Work.bStartedPickup)
            {
                if (Vehicle->IsNavigationActive() || Vehicle->HasPendingWorkStation())
                { Work.Message = Vehicle->GetNavigationStatus(); continue; }
                if (Vehicle->GetNavigationStatus().Contains(TEXT("선반 앞 도착")) ||
                    Vehicle->GetNavigationStatus().Contains(TEXT("삽입구 확인")) || Vehicle->IsRackHeightAlignmentActive())
                {
                    // The selected pallet's opening height is prepared after
                    // final chassis alignment. Do not wait for the older rack
                    // camera search at the previous (travel) fork height.
                    Vehicle->RackHeightTarget.Reset();
                    Vehicle->RackHeightCommand = 0.f;
                    if (Vehicle->StartNavigationToSelectedPallet(Target, true))
                    {
                        Work.bStartedPickup = true;
                        Work.StageStarted = Now;
                        Work.Message = TEXT("RGB-D 자동 집기 시작");
                    }
                    else Work.Message = Vehicle->GetNavigationStatus();
                }
                else if (Now - Work.StageStarted > 8.f) Fail(TEXT("출발 선반 접근 실패: ") + Vehicle->GetNavigationStatus());
                continue;
            }
            if (Vehicle->GetAutoPickupState() == EAutoPickupState::Complete && Vehicle->IsSupportedPallet(Target))
            {
                if (Work.Destination.StartsWith(TEXT("OUTBOUND-")))
                {
                    FVector Position;
                    if (!FindFloorBay(Work.Destination, Position) || IsFloorBayBlocked(Position, Target))
                    { Fail(TEXT("Outbound bay is blocked")); continue; }
                    Vehicle->bTransportHeightAdjusted = false;
                    Vehicle->TransportPhase = AAutomatedForklift::ETransportPhase::PickupWithdraw;
                    Vehicle->TransportPhaseElapsed = 0.f;
                    Vehicle->TransportBackOutStart = Vehicle->GetActorLocation();
                    Vehicle->TransportBackOutTargetCm = 220.f;
                    Work.Status = TEXT("preparing_outbound");
                    Work.Message = TEXT("팔레트 인양 완료: 선반에서 후진한 뒤 포크를 내리는 중");
                    Work.StageStarted = Now;
                    continue;
                }
                const int32 Row = Work.Destination.IsEmpty() ? INDEX_NONE : Work.Destination[0] - TCHAR('A');
                const int32 Slot = FCString::Atoi(*Work.Destination.Mid(2)) - 1;
                if (Work.Destination.Len() != 4 || Row < 0 || Row >= 6 || Slot < 0 || Slot >= 36)
                { Fail(TEXT("목적지 선반 번호 오류")); continue; }
                Vehicle->GoToStation(Row, Slot);
                Work.Status = TEXT("moving"); Work.Message = TEXT("팔레트 적재 확인 · 목적지 이동 중");
                Work.StageStarted = Now;
            }
			else if (Vehicle->GetAutoPickupState() == EAutoPickupState::Failed)
				Fail(TEXT("자동 집기 실패: ") + Vehicle->GetAutoPickupStatus());
			else if (Vehicle->GetAutoPickupState() == EAutoPickupState::Stopped && !Vehicle->IsNavigationActive())
				Fail(TEXT("팔레트 접근 주행 실패: ") + Vehicle->GetNavigationStatus());
            else Work.Message = Vehicle->GetNavigationStatus() + TEXT(" / ") + Vehicle->GetAutoPickupStatus();
            continue;
        }
        if (Work.Status == TEXT("preparing_outbound"))
        {
            if (Vehicle->TransportPhase != AAutomatedForklift::ETransportPhase::None)
            {
                Work.Message = Vehicle->GetNavigationStatus();
                continue;
            }
            if (!Vehicle->IsSupportedPallet(Target)) { Fail(TEXT("출고 준비 중 대상 팔레트 지지 상실: ") + Vehicle->GetNavigationStatus()); continue; }
            if (!Vehicle->bTransportHeightAdjusted || Vehicle->LiftCm > 60.f)
            {
                Fail(TEXT("출고 전 포크 운반 높이 조절 실패: ") + Vehicle->GetNavigationStatus());
                continue;
            }
            FVector Position;
            if (!FindFloorBay(Work.Destination, Position) || IsFloorBayBlocked(Position, Target))
            { Fail(TEXT("출고장 자리가 막혀 있습니다")); continue; }
            const FVector LoadOffset = Vehicle->GetActorTransform().InverseTransformPosition(Target->GetActorLocation());
            FVector Goal = Position - FRotator(0, -90, 0).RotateVector(FVector(LoadOffset.X, LoadOffset.Y, 0));
            Goal.Z = Vehicle->GetActorLocation().Z;
            Vehicle->GoToServicePoint(Goal, true);
            if (!Vehicle->IsNavigationActive()) { Fail(Vehicle->GetNavigationStatus()); continue; }
            Work.Status = TEXT("moving");
            Work.Message = Vehicle->GetNavigationStatus();
            Work.StageStarted = Now;
            continue;
        }
        if (Work.Status == TEXT("moving") || Work.Status == TEXT("unloading") || Work.Status == TEXT("withdrawing"))
        {
            if (Vehicle->RackDropPhase != AAutomatedForklift::ERackDropPhase::Idle)
            {
                Work.bStartedDrop = true;
                Work.Status = Vehicle->RackDropPhase == AAutomatedForklift::ERackDropPhase::Withdraw ||
                    Vehicle->RackDropPhase == AAutomatedForklift::ERackDropPhase::Stow ? TEXT("withdrawing") : TEXT("unloading");
                Work.Message = Vehicle->GetNavigationStatus();
            }
            else if (Work.Destination.StartsWith(TEXT("OUTBOUND-")) && !Vehicle->bNavigationEscapeBackOut &&
                (Vehicle->TransportPhase == AAutomatedForklift::ETransportPhase::Lower ||
                 Vehicle->TransportPhase == AAutomatedForklift::ETransportPhase::Settle ||
                 Vehicle->TransportPhase == AAutomatedForklift::ETransportPhase::Retract ||
                 Vehicle->TransportPhase == AAutomatedForklift::ETransportPhase::BackOut))
            {
                Work.bStartedDrop = true;
                Work.Status = Vehicle->TransportPhase == AAutomatedForklift::ETransportPhase::BackOut ? TEXT("withdrawing") : TEXT("unloading");
                Work.Message = Vehicle->GetNavigationStatus();
            }
            else if (Work.bStartedDrop && !Vehicle->HasSupportedPallet() && !Vehicle->IsNavigationActive() && Vehicle->TransportPhase == AAutomatedForklift::ETransportPhase::None)
            {
                if (Work.Destination.StartsWith(TEXT("OUTBOUND-")))
                {
                    if (!Vehicle->bTransportUnloadGroundVerified || !Vehicle->bTransportUnloadWithdrawalComplete)
                    { Fail(TEXT("출고 실패: 팔레트 안착 또는 포크 이탈을 확인하지 못했습니다")); continue; }
                    FVector BayPosition;
                    if (!FindFloorBay(Work.Destination, BayPosition) || !Work.Target.IsValid() ||
                        FMath::Abs(Work.Target->GetActorLocation().X - BayPosition.X) > 140.f ||
                        FMath::Abs(Work.Target->GetActorLocation().Y - BayPosition.Y) > 180.f)
                    { Fail(TEXT("출고 완료 확인 실패: 화물이 지정된 출고 자리에 없습니다")); continue; }
                    const TWeakObjectPtr<AActor> DepartedPallet = Work.Target;
                    FTimerHandle DepartureTimer;
                    GetWorld()->GetTimerManager().SetTimer(DepartureTimer, FTimerDelegate::CreateLambda([DepartedPallet, BayPosition]()
                    {
                        if (DepartedPallet.IsValid() &&
                            FMath::Abs(DepartedPallet->GetActorLocation().X - BayPosition.X) <= 140.f &&
                            FMath::Abs(DepartedPallet->GetActorLocation().Y - BayPosition.Y) <= 180.f)
                            DepartedPallet->Destroy();
                    }), 5.f, false);
                }
                Work.Status = TEXT("completed"); Work.Message = TEXT("목적지 하역 및 포크 회수 완료"); Work.bTerminal = true;
            }
            else if (!Vehicle->HasSupportedPallet())
			{
				if (Work.MissingSupportSince < 0.f) Work.MissingSupportSince = Now;
				if (Now - Work.MissingSupportSince > 1.5f) Fail(TEXT("목적지 도착 전 팔레트 지지 상실"));
				else Work.Message = TEXT("팔레트 지지 재확인 중");
			}
            else if (!Vehicle->IsNavigationActive() && !Vehicle->HasPendingWorkStation() &&
                Vehicle->TransportPhase == AAutomatedForklift::ETransportPhase::None && Now - Work.StageStarted > 5.f)
            {
                if (Work.Status == TEXT("moving") && !Work.bStartedDrop && Vehicle->IsSupportedPallet(Target) && Work.LoadedNavigationRetries < 3)
                {
                    ++Work.LoadedNavigationRetries;
                    Work.StageStarted = Now;
                    if (Work.Destination.StartsWith(TEXT("OUTBOUND-")))
                    {
                        FVector Bay;
                        if (FindFloorBay(Work.Destination, Bay) && !IsFloorBayBlocked(Bay, Target))
                        {
                            const FVector Offset = Vehicle->GetActorTransform().InverseTransformPosition(Target->GetActorLocation());
                            FVector Goal = Bay - FRotator(0, -90, 0).RotateVector(FVector(Offset.X, Offset.Y, 0));
                            Goal.Z = Vehicle->GetActorLocation().Z;
                            Vehicle->GoToServicePoint(Goal, true);
                        }
                    }
                    else
                    {
                        const int32 Row = Work.Destination.IsEmpty() ? INDEX_NONE : Work.Destination[0] - TCHAR('A');
                        const int32 Slot = FCString::Atoi(*Work.Destination.Mid(2)) - 1;
                        if (Row >= 0 && Row < 6 && Slot >= 0 && Slot < 36) Vehicle->GoToStation(Row, Slot);
                    }
                    Work.Message = FString::Printf(TEXT("적재 확인 후 같은 목적지 재시도 %d/3: %s"), Work.LoadedNavigationRetries, *Vehicle->GetNavigationStatus());
                    UE_LOG(LogTemp, Warning, TEXT("[TRANSPORT_RETRY] vehicle=%d job=%s attempt=%d destination=%s navigation=%d"),
                        Vehicle->GetFleetId() + 1, *Work.Id, Work.LoadedNavigationRetries, *Work.Destination, Vehicle->IsNavigationActive());
                }
                else Fail(TEXT("목적지 이동 중단: ") + Vehicle->GetNavigationStatus());
            }
            else { Work.MissingSupportSince = -1.f; Work.Message = Vehicle->GetNavigationStatus(); }
        }
    }
}
