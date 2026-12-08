#include "Forklift/ForkliftSensorHUD.h"

#include "Forklift/AutomatedForklift.h"
#include "Forklift/ForkliftTransportComponent.h"
#include "Engine/Engine.h"
#include "Forklift/ForkliftSlamComponent.h"
#include "Forklift/ForkliftNavigationSensorComponent.h"
#include "Forklift/ForkliftPlayerController.h"
#include "Forklift/Pallet.h"
#include "Forklift/WoodPallet.h"
#include "EngineUtils.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/Canvas.h"
#include "Engine/TextureRenderTarget2D.h"
#include "GameFramework/PlayerController.h"

void AForkliftSensorHUD::DrawHUD()
{
	Super::DrawHUD();
	if (!Canvas || !PlayerOwner) return;
	AAutomatedForklift* Forklift = Cast<AAutomatedForklift>(PlayerOwner->GetPawn());
	if (!IsValid(Forklift)) return;

	const bool bShowDiagnostics = Forklift->IsStatusHudVisible();
	const auto DrawBatteryPanel = [this, Forklift]()
	{
		const UForkliftTransportComponent* Battery = Forklift->TransportCoordinator;
		if (!Battery) return;
		const float Percent = FMath::Clamp(Battery->GetBatteryPercent(), 0.f, 100.f);
		const FLinearColor Color = Percent <= Battery->LowBatteryPercent ? FLinearColor(1.f,.25f,.15f) : FLinearColor(.2f,.8f,1.f);
		const FBox2D Panel = UForkliftTransportComponent::BatteryPanelRect(Canvas->SizeX);
		const float X = Panel.Min.X, Y = Panel.Min.Y, Width = Panel.GetSize().X;
		DrawRect(FLinearColor(.015f,.025f,.04f,.94f), X, Y, Width, Panel.GetSize().Y);
		DrawText(FString::Printf(TEXT("배터리 %.1f%%"), Percent), Color, X + 10.f, Y + 6.f, nullptr, .82f);
		DrawRect(FLinearColor(.16f,.2f,.25f), X + 10.f, Y + 29.f, Width - 20.f, 8.f);
		DrawRect(Color, X + 10.f, Y + 29.f, (Width - 20.f) * Percent / 100.f, 8.f);
	};
    // C++-only Chaos/load telemetry.  This panel deliberately does not depend
	// on a Widget Blueprint, so it remains available after map or UI merges.
	const float PhysicsPanelWidth = 310.f;
	const float PhysicsPanelX = Canvas->SizeX - PhysicsPanelWidth - 18.f;
	const float PhysicsPanelY = 18.f;
	if (bShowDiagnostics)
	{
	DrawRect(FLinearColor(.015f, .025f, .04f, .92f), PhysicsPanelX, PhysicsPanelY, PhysicsPanelWidth, 128.f);
	DrawText(TEXT("하중 / Chaos 물리 상태"), FLinearColor(0.f, .85f, 1.f), PhysicsPanelX + 10.f, PhysicsPanelY + 8.f, nullptr, .82f);
	DrawText(FString::Printf(TEXT("지지 하중: %.0f kg  |  속도: %.0f%%"), Forklift->GetSupportedLoadKg(), Forklift->GetCurrentDriveSpeedMultiplier() * 100.f), FLinearColor::White, PhysicsPanelX + 10.f, PhysicsPanelY + 34.f, nullptr, .66f);
	DrawText(FString::Printf(TEXT("표면 마찰: %.2f  |  충돌: %s"), Forklift->GetActiveLoadFriction(), *Forklift->GetActiveLoadCollisionStatus()), FLinearColor::White, PhysicsPanelX + 10.f, PhysicsPanelY + 54.f, nullptr, .60f);
	DrawText(TEXT("질량/마찰/감쇠: C++ Chaos 적용"), FLinearColor(.65f, .9f, .7f), PhysicsPanelX + 10.f, PhysicsPanelY + 78.f, nullptr, .60f);
	DrawText(TEXT("포크가 실제 지지할 때만 하중 반영"), FLinearColor(.75f, .8f, .9f), PhysicsPanelX + 10.f, PhysicsPanelY + 98.f, nullptr, .56f);

	DrawText(FString::Printf(TEXT("안정 여유 %.1fcm | 전복 %s"), Forklift->GetCurrentStabilityMarginCm(),
		Forklift->IsStabilityLimitActive() ? TEXT("주의") : TEXT("정상")), FLinearColor::Yellow,
		PhysicsPanelX + 10.f, PhysicsPanelY + 112.f, nullptr, .56f);

	}

	const auto DrawNavigationPanel = [this, Forklift, bShowDiagnostics]()
	{
		if (Forklift->RackMenuZone != INDEX_NONE)
		{
			for (int32 Slot = 0; Slot <= AAutomatedForklift::RackSlotCount; ++Slot)
			{
				const bool bMove = Slot == AAutomatedForklift::RackSlotCount;
				const FBox2D Button = AAutomatedForklift::RackMenuButtonRect(Canvas->SizeX, Canvas->SizeY, Slot);
				const bool bHighlighted = bMove ? Forklift->RackMenuSlot != INDEX_NONE : Forklift->RackMenuSlot == Slot;
				DrawRect(bHighlighted ? FLinearColor(.1f,.48f,.29f,1.f) : FLinearColor(.06f,.19f,.27f,.98f), Button.Min.X, Button.Min.Y, Button.GetSize().X, Button.GetSize().Y);
				const FString Label = bMove ? TEXT("이동") : FString::Printf(TEXT("%c-%02d"), TCHAR('A' + Forklift->RackMenuZone), Slot + 1);
				DrawText(Label, FLinearColor::White, Button.Min.X+4.f, Button.Min.Y+7.f, nullptr, .65f);
			}
		}
		if (!bShowDiagnostics) return;
		TArray<FString> Lines;
		Forklift->GetNavigationDiagnosticLines(Lines);
		const float Width = FMath::Min(510.f, Canvas->SizeX * .43f);
		const float Height = 48.f + Lines.Num() * 20.f;
		const float X = Canvas->SizeX - Width - 18.f, Y = Canvas->SizeY - Height - 16.f;
		DrawRect(FLinearColor(.015f,.025f,.04f,.94f), X, Y, Width, Height);
		DrawText(TEXT("주행 / 센서 / 복구 상태"), FLinearColor(0.f,.85f,1.f), X+10.f,Y+8.f,nullptr,.85f);
		for (int32 I=0; I<Lines.Num(); ++I)
			DrawText(Lines[I], I==Lines.Num()-1 ? FLinearColor::Yellow : FLinearColor::White, X+10.f,Y+32.f+I*20.f,nullptr,.65f);
	};
	const bool bRunning = Forklift->GetAutoPickupState() == EAutoPickupState::Detecting || Forklift->GetAutoPickupState() == EAutoPickupState::Approaching || Forklift->GetAutoPickupState() == EAutoPickupState::Aligning || Forklift->GetAutoPickupState() == EAutoPickupState::Inserting || Forklift->GetAutoPickupState() == EAutoPickupState::Lifting;

	const float ButtonY = Canvas->SizeY - 72.f;
	DrawRect(FLinearColor(.07f, .29f, .48f, .94f), 530.f, ButtonY, 220.f, 48.f);
	DrawText(TEXT("대상 지도 (Tab)"), FLinearColor::White, 543.f, ButtonY + 12.f, nullptr, .9f);
	DrawRect(FLinearColor(.31f, .31f, .12f, .94f), 760.f, ButtonY, 220.f, 48.f);
	DrawText(TEXT("편대 배치 (Y)"), FLinearColor::White, 773.f, ButtonY + 12.f, nullptr, .9f);
	DrawText(FString::Printf(TEXT("편대 %d/3 | %s | 안전 시험 T: 이동 장애물  X: 비상 정지"),
		Forklift->GetDeployedFleetSize(), *Forklift->GetFleetOperationStatus()),
		FLinearColor::Yellow, 530.f, ButtonY - 22.f, nullptr, .65f);
	const FBox2D NavButton=AAutomatedForklift::NavigationButtonRect(Canvas->SizeY);
	for (int32 Index = 0; Index < AAutomatedForklift::WorkStationCount; ++Index)
	{
		const bool bSelected = Forklift->RackMenuZone == Index || Forklift->GetSelectedWorkStation() == Index;
		const FBox2D Rect = AAutomatedForklift::WorkStationButtonRect(Canvas->SizeY, Index);
		DrawRect(bSelected ? FLinearColor(.1f,.48f,.29f,.95f) : FLinearColor(.09f,.28f,.38f,.95f), Rect.Min.X, Rect.Min.Y, Rect.GetSize().X, Rect.GetSize().Y);
		DrawText(AAutomatedForklift::WorkStationLabel(Index), FLinearColor::White, Rect.Min.X+8.f, Rect.Min.Y+13.f, nullptr, .8f);
	}
	const bool NavActive = Forklift->IsNavigationActive() || Forklift->HasPendingWorkStation();
	DrawRect(NavActive ? FLinearColor(.65f,.12f,.08f,.95f) : FLinearColor(.05f,.3f,.55f,.95f),NavButton.Min.X,NavButton.Min.Y,NavButton.GetSize().X,NavButton.GetSize().Y);

	DrawText(NavActive ? TEXT("이동 정지 / 대기 취소") : TEXT("자동 탐색 시작 (순찰)"), FLinearColor::White,NavButton.Min.X+16.f,NavButton.Min.Y+12.f,nullptr,1.f);
	DrawText(TEXT("지도 클릭: 선택한 위치로 바로 출발 / L: 라이다 / M: 지도"),FLinearColor::White,24.f,NavButton.Min.Y-20.f,nullptr,.72f);

	DrawRect(bRunning ? FLinearColor(.65f, .18f, .12f, .92f) : FLinearColor(.08f, .32f, .12f, .92f), 24.f, ButtonY, 240.f, 48.f);
	DrawText(bRunning ? TEXT("작업 중지") : TEXT("파레트 자동 집기"), FLinearColor::White, 40.f, ButtonY + 13.f, nullptr, 1.f);
	DrawText(FString::Printf(TEXT("Auto: %s - %s"), *AAutomatedForklift::AutoPickupStateToString(Forklift->GetAutoPickupState()), *Forklift->GetAutoPickupStatus()), FLinearColor::White, 24.f, ButtonY - 24.f, nullptr, .78f);
	if (const AForkliftPlayerController* Controller = Cast<AForkliftPlayerController>(PlayerOwner)) DrawText(Controller->GetWoodPalletPlacementStatus(), FLinearColor::Yellow, 274.f, ButtonY - 24.f, nullptr, .75f);
	// This panel is independent of V preview and K collision debug. It is drawn
	// only to the player HUD, never into the sensor render target.
	if (bShowDiagnostics)
	{
	TArray<FString> Diagnostics; Forklift->GetAutoPickupDiagnosticLines(Diagnostics);

	const float PanelWidth = 430.f, LineHeight = 20.f, PanelHeight = 30.f + Diagnostics.Num() * LineHeight;
	const float PanelX = Canvas->SizeX - PanelWidth - 18.f, PanelY = FMath::Max(90.f, Canvas->SizeY - PanelHeight - 190.f);
	DrawRect(FLinearColor(.02f, .02f, .02f, .82f), PanelX, PanelY, PanelWidth, PanelHeight);
	DrawText(TEXT("자동 집기 상태"), FLinearColor(0.f, .85f, .85f, 1.f), PanelX + 10.f, PanelY + 7.f, nullptr, .85f);
	for (int32 Index = 0; Index < Diagnostics.Num(); ++Index) DrawText(Diagnostics[Index], FLinearColor::White, PanelX + 10.f, PanelY + 28.f + Index * LineHeight, nullptr, .68f);
	}
		// The map owns the left preview area only while RGB-D preview is hidden.
		// This prevents the SLAM map from covering the live depth/RGB pair.
		if (const UForkliftSlamComponent* Slam = Forklift->FindComponentByClass<UForkliftSlamComponent>(); Slam && Slam->bShowMap && Forklift->GetPalletSensorDisplayMode() == 0)
	{
		const float MX = 20.f, MY = 100.f, Size = FMath::Min(300.f, Canvas->SizeY * .40f);
		const float Scale = Size / 3000.f;
		const FVector2D Pose = Forklift->GetNavigationMapPose();
		DrawRect(FLinearColor(.025f, .035f, .05f, .94f), MX, MY, Size, Size);
		for (const auto& Cell : Slam->GetCells())
		{
			const FVector2D Delta = (FVector2D(Cell.Key.X + .5f, Cell.Key.Y + .5f) * UForkliftSlamComponent::CellCm - Pose) * Scale;
			const float PX = Size * .5f + Delta.Y, PY = Size * .5f - Delta.X;
			if (PX < 0.f || PY < 0.f || PX > Size - 3.f || PY > Size - 3.f) continue;
			const FLinearColor Color = Cell.Value >= 3 ? FLinearColor(.1f, .9f, .7f) :
				(Cell.Value < 0 ? FLinearColor(.22f, .27f, .32f) : FLinearColor(.12f, .15f, .19f));
			DrawRect(Color, MX + PX, MY + PY, FMath::Max(1.f, UForkliftSlamComponent::CellCm * Scale), FMath::Max(1.f, UForkliftSlamComponent::CellCm * Scale));
		}
				for (const FVector2D& Point : Forklift->GetNavigationRoute())
		{
			const FVector2D D = (Point - Pose) * Scale;
			const float X = Size*.5f+D.Y, Y = Size*.5f-D.X;
			if (X>=0 && Y>=0 && X<Size-3 && Y<Size-3)
				DrawRect(FLinearColor(.1f,.5f,1.f), MX+X, MY+Y, 3.f, 3.f);
		}
		for (int32 Index = 0; Index < AAutomatedForklift::WorkStationCount; ++Index)
		{
			if (!Forklift->IsWorkStationRegistered(Index)) continue;
			const FVector2D D = (Forklift->GetWorkStationPosition(Index) - Pose) * Scale;
			const float X = Size * .5f + D.Y, Y = Size * .5f - D.X;
			if (X < 5.f || Y < 5.f || X > Size - 36.f || Y > Size - 15.f) continue;
			const FLinearColor Color = Index == 0 ? FLinearColor(0.f, .85f, 1.f) : FLinearColor::Yellow;
			DrawRect(Color, MX + X - 3.f, MY + Y - 3.f, 6.f, 6.f);
			DrawText(AAutomatedForklift::WorkStationLabel(Index), Color, MX + X + 5.f, MY + Y - 7.f, nullptr, .7f);
		}
		if (Forklift->HasNavigationGoal())
		{
			const FVector2D D=(Forklift->GetNavigationGoal()-Pose)*Scale;
			const float X=Size*.5f+D.Y, Y=Size*.5f-D.X;
			if (X>=4 && Y>=4 && X<Size-4 && Y<Size-4)
				DrawRect(FLinearColor(1.f,.2f,.8f),MX+X-4,MY+Y-4,8.f,8.f);
		}
		const float CX = MX + Size * .5f, CY = MY + Size * .5f;
		DrawRect(FLinearColor::Yellow, CX - 3.f, CY - 3.f, 6.f, 6.f);
		DrawLine(CX, CY, CX + FMath::Sin(Forklift->GetNavigationMapHeading()) * 18.f, CY - FMath::Cos(Forklift->GetNavigationMapHeading()) * 18.f, FLinearColor::Yellow, 2.f);
		DrawText(TEXT("LiDAR / SLAM | 클릭해 탐색된 목표 선택"), FLinearColor::White, MX, MY - 20.f, nullptr, .8f);
		DrawText(Slam->GetStatus(), FLinearColor::Yellow, MX, MY + Size + 4.f, nullptr, .75f);
		DrawText(FString::Printf(TEXT("x %.2f m  y %.2f m | match %.0f%%"), Pose.X / 100., Pose.Y / 100., Slam->GetConfidence() * 100.f), FLinearColor::White, MX, MY + Size + 22.f, nullptr, .75f);
		DrawText(TEXT("M: map  B: reset  L: LiDAR rays"), FLinearColor::White, MX, MY + Size + 40.f, nullptr, .75f);
		DrawText(FString::Printf(TEXT("Scans: %d | Map updates: %d"), Slam->GetScanCount(), Slam->GetMapUpdateCount()), FLinearColor::White, MX, MY + Size + 58.f, nullptr, .75f);
		if (const auto* Sensor = Forklift->FindComponentByClass<UForkliftNavigationSensorComponent>())
		{
			// Sensor-local preview stays live even when map localization is uncertain.
			const float LX = MX + Size + 12.f, LY = MY, LS = FMath::Min(160.f, Size);
			DrawRect(FLinearColor(.02f, .035f, .05f, .95f), LX, LY, LS, LS);
			DrawText(TEXT("LIVE LiDAR (all elevations)"), FLinearColor::White, LX, LY - 18.f, nullptr, .65f);
			const float Range = FMath::Max(Sensor->MaximumRangeCm, 1.f);
			for (const auto& Ray : Sensor->GetLatestScan().Samples)
			{
				if (!Ray.bValid) continue;
				const float PX = LS * .5f + Ray.LocalPointCm.Y / Range * (LS * .48f);
				const float PY = LS * .5f - Ray.LocalPointCm.X / Range * (LS * .48f);
				DrawRect(FLinearColor::Green, LX + PX, LY + PY, 2.f, 2.f);
			}
			DrawRect(FLinearColor::Yellow, LX + LS * .5f - 2.f, LY + LS * .5f - 2.f, 4.f, 4.f);
		}
	}

	UTextureRenderTarget2D* SensorImage = Forklift->GetPalletSensorRenderTarget();
	const int32 Mode = Forklift->GetPalletSensorDisplayMode();
	if (SensorImage && Mode != 0)
	{

	const float Aspect = static_cast<float>(SensorImage->SizeX) / FMath::Max(1, SensorImage->SizeY);

	const float Width = Mode == 1 ? Canvas->SizeX * .30f : Canvas->SizeX * .43f;
	const float Height = Width / Aspect;
	// V presents the matched pair vertically on the left.  The diagnostics panel
	// remains on the right, so neither image hides the automatic-state reasons.
	const float DepthX = 24.f, DepthY = 88.f;
	const float X = DepthX;
	const float Y = DepthY + Height + 16.f;
	const int32 DebugView = Forklift->GetVisionDebugViewMode();
	const int32 DepthView = Forklift->GetDepthDebugViewMode();
	// V always presents the synchronized raw depth beside RGB.  This visualization
	// uses a fixed sensor range, not per-frame normalization, and never feeds the
	// displayed colours back into RGB-D measurement.
	const int32 DW=SensorImage->SizeX,DH=SensorImage->SizeY; const TArray<float>& Depth=Forklift->GetLatestDepthCm(); float MinD=0.f,MaxD=0.f; Forklift->GetDepthDisplayRange(MinD,MaxD);
	DrawRect(FLinearColor(.12f,0.f,.18f,1.f),DepthX,DepthY,Width,Height);
	// Canvas draws one item per sample; a stride of eight cuts the preview's
	// draw calls by 75% while leaving the raw depth and detector untouched.
	constexpr int32 DepthPreviewStride = 8;
	if (Forklift->IsDepthFrameValid()) for (int32 PY=0;PY<DH;PY+=DepthPreviewStride) for (int32 PX=0;PX<DW;PX+=DepthPreviewStride) if (Depth.IsValidIndex(PY*DW+PX))
	{
		const float D=Depth[PY*DW+PX]; const bool bSensorValid=FMath::IsFinite(D)&&D>=Forklift->GetDepthSensorMinimumCm()&&D<=Forklift->GetDepthSensorMaximumCm(); const bool bInRange=bSensorValid&&D>=MinD&&D<=MaxD; const float N=bInRange?FMath::Clamp((D-MinD)/FMath::Max(1.f,MaxD-MinD),0.f,1.f):0.f;
		// Purple is invalid transport data. Cyan/orange are valid raw values
		// outside the selected display range, never silently converted to zero.
		const bool bColour = (DepthView & 1) != 0;
		const FLinearColor C=!bSensorValid?FLinearColor(.55f,0.f,.8f,1.f):(D<MinD?FLinearColor(0.f,.75f,1.f,1.f):(D>MaxD?FLinearColor(1.f,.28f,.05f,1.f):(bColour?FLinearColor(1.f-N,N,.15f,1.f):FLinearColor(N,N,N,1.f))));
		DrawRect(C,DepthX+Width*PX/DW,DepthY+Height*PY/DH,Width*DepthPreviewStride/DW+1.f,Height*DepthPreviewStride/DH+1.f);
	}
	DrawRect(FLinearColor::White,DepthX,DepthY,Width,1.f); DrawRect(FLinearColor::White,DepthX,DepthY+Height-1.f,Width,1.f); DrawRect(FLinearColor::White,DepthX,DepthY,1.f,Height); DrawRect(FLinearColor::White,DepthX+Width-1.f,DepthY,1.f,Height);
	const float DepthAge=Forklift->GetWorld()?FMath::Max(0.f,Forklift->GetWorld()->GetTimeSeconds()-Forklift->GetDepthFrameTimestampSeconds()):-1.f;
	const float CentreDepth = Depth.IsValidIndex((DH / 2) * DW + DW / 2) ? Depth[(DH / 2) * DW + DW / 2] : -1.f;
	DrawText(FString::Printf(TEXT("Depth %d/%d %s age %.2fs | display %.0f..%.0f cm | U close/wide + grey/colour"),Forklift->GetDepthFrameId(),Forklift->GetSensorFrameId(),Forklift->IsDepthFrameValid()?TEXT("synced"):TEXT("invalid"),DepthAge,MinD,MaxD),FLinearColor::White,DepthX+8.f,DepthY+8.f,nullptr,.52f);
	DrawText(FString::Printf(TEXT("centre Z: %s | purple=invalid cyan=below-display orange=above-display"), CentreDepth > 0.f ? *FString::Printf(TEXT("%.1f cm"), CentreDepth) : TEXT("unmeasured")),FLinearColor::White,DepthX+8.f,DepthY+23.f,nullptr,.50f);
	for (int32 Tick=0; Tick<=4; ++Tick) { const float TX=DepthX+Width*Tick/4.f; DrawLine(TX,DepthY+Height-8.f,TX,DepthY+Height,FLinearColor::White,.5f); DrawText(FString::Printf(TEXT("%.0f"),FMath::Lerp(MinD,MaxD,Tick/4.f)),FLinearColor::White,TX-10.f,DepthY+Height-20.f,nullptr,.38f); }
	const bool bCpuView = DebugView == 5;
	const bool bMaskView = !bCpuView && DebugView >= 1 && DebugView <= 4;
	if (DebugView == 0) DrawTexture(SensorImage, X, Y, Width, Height, 0.f, 0.f, 1.f, 1.f, FLinearColor::White, BLEND_Opaque);
	else if (bCpuView)
	{
		DrawRect(FLinearColor::Black, X, Y, Width, Height);
		const TArray<FColor>& Cpu = Forklift->GetLatestRgbCpuPixels();
		if (Cpu.Num() != DW * DH)
		{
			DrawText(FString::Printf(TEXT("CPU RGB unavailable for capture cycle %d (have %d / need %d pixels)"), Forklift->GetSensorFrameId(), Cpu.Num(), DW * DH), FLinearColor::Yellow, X + 12.f, Y + Height * .5f, nullptr, .65f);
		}
		else for (int32 PY=0; PY<DH; PY+=8) for (int32 PX=0; PX<DW; PX+=8)
			DrawRect(FLinearColor::FromSRGBColor(Cpu[PY*DW+PX]), X+Width*PX/DW, Y+Height*PY/DH, Width*8.f/DW+1.f, Height*8.f/DH+1.f);
	}
	else
	{
		DrawRect(FLinearColor::Black, X, Y, Width, Height);
		const TArray<uint8>& Mask = DebugView == 1 ? Forklift->GetVisionRegionMask() : (DebugView == 2 ? Forklift->GetVisionRgbBodyMask() : (DebugView == 3 ? Forklift->GetVisionBodyMask() : Forklift->GetVisionMask())); const int32 MW = Forklift->GetVisionMaskWidth(), MH = Forklift->GetVisionMaskHeight();

		// A 2x decimated canvas rendering keeps this diagnostic view cheap while
		// still revealing whether forks/shadows merge the opening regions.
		if (MW <= 0 || MH <= 0 || Mask.Num() != MW * MH)
		{
			DrawText(FString::Printf(TEXT("%s unavailable for vision frame %d"), *Forklift->GetVisionDebugViewName(), Forklift->GetSensorFrameId()), FLinearColor::Yellow, X + 12.f, Y + Height * .5f, nullptr, .65f);
		}
		else for (int32 MY = 0; MY < MH; MY += 2) for (int32 MX = 0; MX < MW; MX += 2) if (Mask[MY * MW + MX]) DrawRect(FLinearColor::White, X + Width * MX / MW, Y + Height * MY / MH, Width * 2.f / MW + 1.f, Height * 2.f / MH + 1.f);
	}

	DrawRect(FLinearColor::White, X, Y, Width, 1.f);
	DrawRect(FLinearColor::White, X, Y + Height - 1.f, Width, 1.f);
	DrawRect(FLinearColor::White, X, Y, 1.f, Height);
	DrawRect(FLinearColor::White, X + Width - 1.f, Y, 1.f, Height);
	// HUD-only alignment reference: it is not written to the sensor render target.
	const float CX = X + Width * .5f, CY = Y + Height * .5f;
	DrawLine(CX - 12.f, CY, CX + 12.f, CY, FLinearColor::Green, 1.5f);
	DrawLine(CX, CY - 12.f, CX, CY + 12.f, FLinearColor::Green, 1.5f);

	DrawText(FString::Printf(TEXT("O mode %d: %s"), DebugView, *Forklift->GetVisionDebugViewName()), FLinearColor::White, X + 8.f, Y + 8.f, nullptr, .8f);
	DrawText(Forklift->GetVisionDebugViewStatus(), FLinearColor(.85f, .85f, .85f, 1.f), X + 8.f, Y + 66.f, nullptr, .39f);
	const FString CaptureSettings = Forklift->GetLastRgbCaptureSettings();
	if (!CaptureSettings.IsEmpty())
		DrawText(CaptureSettings, FLinearColor(.70f, .85f, 1.f, 1.f), X + 8.f, Y + 25.f, nullptr, .40f);
	DrawText(FString::Printf(TEXT("1: light/camera audit | 2: EV sweep | 3: %s profile | 4: manual/bounded auto | 5: current reference"), Forklift->IsUsingLegacyRgbCaptureProfile() ? TEXT("legacy") : TEXT("current")), FLinearColor(.7f, 1.f, .7f, 1.f), X + 8.f, Y + 39.f, nullptr, .45f);
	DrawText(Forklift->GetRgbExposureDiagnosticStatus(), FLinearColor(.95f, .9f, .45f, 1.f), X + 8.f, Y + 52.f, nullptr, .43f);
	DrawText(Forklift->GetLastRgbReadStatistics(), FLinearColor(.75f, .9f, 1.f, 1.f), X + 8.f, Y + Height - 20.f, nullptr, .52f);
	// Mode zero is deliberately a clean source view.  It lets us distinguish a
	// capture/tonemapping fault from the HUD-only grid, masks, and candidate
	// overlays below; none of these canvas diagnostics are part of the RT.
	// Keep coarse-cell labels and quadtree leaves in detailed diagnostics only;
	// O=0/O=1 remain comparable source/mask views.
	if (Forklift->IsDetailedSensorDiagnostics() && DebugView != 0 && !bCpuView)
	{
	// Coarse grid and body region are player-HUD diagnostics only.
	const int32 GridX = Forklift->GetVisionCoarseGridColumns(), GridY = Forklift->GetVisionCoarseGridRows();
	const TArray<int32>& Labels = Forklift->GetVisionCoarseLabels();
	for (int32 GY = 0; GY < GridY; ++GY) for (int32 GX = 0; GX < GridX; ++GX)
	{
		const int32 Label = Labels.IsValidIndex(GY * GridX + GX) ? Labels[GY * GridX + GX] : -1;
		if (Label < 0) continue;
		const FLinearColor RegionColor = FLinearColor::MakeFromHSV8(static_cast<uint8>((Label * 67) % 255), 190, 255).CopyWithNewOpacity(.12f);
		DrawRect(RegionColor, X + Width * GX / GridX, Y + Height * GY / GridY, Width / GridX, Height / GridY);
		DrawText(FString::FromInt(Label), RegionColor.CopyWithNewOpacity(.9f), X + Width * GX / GridX + 2.f, Y + Height * GY / GridY + 2.f, nullptr, .45f);
	}
	for (int32 GX = 1; GX < GridX; ++GX) DrawLine(X + Width * GX / GridX, Y, X + Width * GX / GridX, Y + Height, FLinearColor(.2f, .5f, 1.f, .45f), .5f);
	for (int32 GY = 1; GY < GridY; ++GY) DrawLine(X, Y + Height * GY / GridY, X + Width, Y + Height * GY / GridY, FLinearColor(.2f, .5f, 1.f, .45f), .5f);
	const FIntRect& Body = Forklift->GetVisionBodyBounds();
	if (Body.Max.X > Body.Min.X && Forklift->GetVisionMaskWidth() > 0)
	{
		const float ScaleX = Width / Forklift->GetVisionMaskWidth(), ScaleY = Height / Forklift->GetVisionMaskHeight();
		const float BX = X + Body.Min.X * ScaleX, BY = Y + Body.Min.Y * ScaleY, BW = (Body.Max.X - Body.Min.X) * ScaleX, BH = (Body.Max.Y - Body.Min.Y) * ScaleY;
		DrawRect(FLinearColor(.1f, .55f, 1.f, 1.f), BX, BY, BW, 1.5f); DrawRect(FLinearColor(.1f, .55f, 1.f, 1.f), BX, BY + BH, BW, 1.5f); DrawRect(FLinearColor(.1f, .55f, 1.f, 1.f), BX, BY, 1.5f, BH); DrawRect(FLinearColor(.1f, .55f, 1.f, 1.f), BX + BW, BY, 1.5f, BH);
	}
	const TArray<FIntRect>& FineCells = Forklift->GetVisionSubdivisionCells(); const TArray<int32>& FineDepths = Forklift->GetVisionSubdivisionDepths();
	for (int32 Index = 0; Index < FineCells.Num(); ++Index)
	{
		const FIntRect& Cell = FineCells[Index]; const float SX = Width / FMath::Max(1, SensorImage->SizeX), SY = Height / FMath::Max(1, SensorImage->SizeY);
		DrawRect(FLinearColor(.75f, .2f, 1.f, .35f), X + Cell.Min.X * SX, Y + Cell.Min.Y * SY, (Cell.Max.X - Cell.Min.X) * SX, 1.f);
		if (FineDepths.IsValidIndex(Index) && FineDepths[Index] > 0) DrawText(FString::FromInt(FineDepths[Index]), FLinearColor(.75f,.2f,1.f,.65f), X + Cell.Min.X * SX + 1.f, Y + Cell.Min.Y * SY + 1.f, nullptr, .35f);
	}
	const TArray<FVisionCandidateDebug>& Candidates = Forklift->GetVisionCandidates();
	if (!Forklift->GetVisionFailureReason().IsEmpty()) DrawText(FString::Printf(TEXT("Vision: %s"), *Forklift->GetVisionFailureReason()), FLinearColor::Red, X + 8.f, Y + 28.f, nullptr, .70f);

	for (int32 Index = 0; Index < Candidates.Num(); ++Index)
	{
		const FVisionCandidateDebug& Candidate = Candidates[Index];
		const FLinearColor Color = Candidate.bSelected ? FLinearColor(.1f, 1.f, .15f, 1.f) : FLinearColor(1.f, .15f, .15f, 1.f);
		const float BX = X + (Candidate.Center.X - Candidate.Extent.X) * (Width / SensorImage->SizeX), BY = Y + (Candidate.Center.Y - Candidate.Extent.Y) * (Height / SensorImage->SizeY);
		const float BW = Candidate.Extent.X * 2.f * (Width / SensorImage->SizeX), BH = Candidate.Extent.Y * 2.f * (Height / SensorImage->SizeY);
		DrawRect(Color, BX, BY, BW, 1.5f); DrawRect(Color, BX, BY + BH, BW, 1.5f); DrawRect(Color, BX, BY, 1.5f, BH); DrawRect(Color, BX + BW, BY, 1.5f, BH);
		DrawText(FString::Printf(TEXT("%d"), Index + 1), Color, BX + 2.f, BY + 2.f, nullptr, .8f);
	}
	DrawText(TEXT("녹색: 선택된 쌍 / 빨강: 후보 또는 탈락"), FLinearColor::White, X + 8.f, Y + Height - 20.f, nullptr, .65f);
	const FOpeningDetection& Detection = Forklift->GetOpeningDetection();
	if (Detection.bValid)
	{

		// Yellow is reserved for a control-eligible RGB-D target.  Cyan makes a
		// measured-but-held candidate visible without presenting it as an automatic
		// pickup target; orange remains an RGB-only proposal.
		const FLinearColor OpeningColor = Detection.bControlEligible ? FLinearColor::Yellow : (Detection.bDepthValid ? FLinearColor(0.f,.8f,1.f,1.f) : FLinearColor(1.f,.45f,.05f,1.f));
		const float SX = Width / FMath::Max(1, SensorImage->SizeX), SY = Height / FMath::Max(1, SensorImage->SizeY);
		const auto DrawOpening = [this, X, Y, SX, SY, OpeningColor](const FVector2D& Center, const FVector2D& Extent)
		{
			const float BX = X + (Center.X - Extent.X) * SX, BY = Y + (Center.Y - Extent.Y) * SY, BW = Extent.X * 2.f * SX, BH = Extent.Y * 2.f * SY;
			DrawRect(OpeningColor, BX, BY, BW, 1.5f); DrawRect(OpeningColor, BX, BY + BH, BW, 1.5f); DrawRect(OpeningColor, BX, BY, 1.5f, BH); DrawRect(OpeningColor, BX + BW, BY, 1.5f, BH);
		};
		DrawOpening(Detection.LeftCenter, Detection.LeftExtent); DrawOpening(Detection.RightCenter, Detection.RightExtent);
		const auto DrawDepthOpening = [this, DepthX, DepthY, Width, Height, SensorImage, OpeningColor](const FVector2D& Center, const FVector2D& Extent)
		{
			const float SX=Width/FMath::Max(1,SensorImage->SizeX), SY=Height/FMath::Max(1,SensorImage->SizeY); const float BX=DepthX+(Center.X-Extent.X)*SX,BY=DepthY+(Center.Y-Extent.Y)*SY,BW=Extent.X*2.f*SX,BH=Extent.Y*2.f*SY;
			DrawRect(OpeningColor,BX,BY,BW,1.5f);DrawRect(OpeningColor,BX,BY+BH,BW,1.5f);DrawRect(OpeningColor,BX,BY,1.5f,BH);DrawRect(OpeningColor,BX+BW,BY,1.5f,BH);
		};
		DrawDepthOpening(Detection.LeftCenter, Detection.LeftExtent); DrawDepthOpening(Detection.RightCenter, Detection.RightExtent);
		const FString OpeningLabel = Detection.bControlEligible ? FString::Printf(TEXT("CONTROL TARGET RGB-D: %.2f dist %.0fcm lateral %.1fcm"), Detection.Confidence, Detection.EstimatedDistanceCm, Detection.EstimatedLateralCm) : (Detection.bDepthValid ? FString::Printf(TEXT("RGB-D candidate (control held): %.2f mono %.0fcm front %.0fcm"), Detection.Confidence, Detection.MonocularDistanceCm, Detection.FrontOpticalDepthCm) : FString::Printf(TEXT("RGB candidate only: %.2f — front depth missing"), Detection.Confidence));
		DrawText(OpeningLabel, OpeningColor, X + 8.f, Y + 28.f, nullptr, .68f);

	}
	}

	// The raw RGB (O=0) and region-mask (O=1) previews must show the very same
	// current-frame result.  This is HUD-only: it neither changes the detector nor
	// lets a previous target masquerade as a new measurement.
	if (DebugView == 0 || DebugView == 1)
	{
		const float OverlaySX = Width / FMath::Max(1, SensorImage->SizeX);
		const float OverlaySY = Height / FMath::Max(1, SensorImage->SizeY);
		const auto DrawSolidOpening = [this, OverlaySX, OverlaySY](float BaseX, float BaseY, const FVector2D& Center, const FVector2D& Extent, const FLinearColor& Color)
		{
			const float BX=BaseX+(Center.X-Extent.X)*OverlaySX, BY=BaseY+(Center.Y-Extent.Y)*OverlaySY, BW=Extent.X*2.f*OverlaySX, BH=Extent.Y*2.f*OverlaySY;
			DrawRect(Color,BX,BY,BW,1.5f); DrawRect(Color,BX,BY+BH,BW,1.5f); DrawRect(Color,BX,BY,1.5f,BH); DrawRect(Color,BX+BW,BY,1.5f,BH);
		};
		const auto DrawDashedOpening = [this, OverlaySX, OverlaySY](float BaseX, float BaseY, const FVector2D& Center, const FVector2D& Extent, const FLinearColor& Color)
		{
			const float BX=BaseX+(Center.X-Extent.X)*OverlaySX, BY=BaseY+(Center.Y-Extent.Y)*OverlaySY, BW=Extent.X*2.f*OverlaySX, BH=Extent.Y*2.f*OverlaySY;
			for(float Offset=0.f;Offset<BW;Offset+=8.f){DrawLine(BX+Offset,BY,BX+FMath::Min(Offset+4.f,BW),BY,Color,1.f);DrawLine(BX+Offset,BY+BH,BX+FMath::Min(Offset+4.f,BW),BY+BH,Color,1.f);}
			for(float Offset=0.f;Offset<BH;Offset+=8.f){DrawLine(BX,BY+Offset,BX,BY+FMath::Min(Offset+4.f,BH),Color,1.f);DrawLine(BX+BW,BY+Offset,BX+BW,BY+FMath::Min(Offset+4.f,BH),Color,1.f);}
		};
		const FOpeningDetection& Detection = Forklift->GetOpeningDetection();
		if (Detection.bValid)
		{
			// Yellow means a fresh, control-eligible RGB-D pair.  Cyan/orange are
			// intentionally not automatic-pickup targets.
			const FLinearColor Color=Detection.bControlEligible?FLinearColor::Yellow:(Detection.bDepthValid?FLinearColor(0.f,.8f,1.f,1.f):FLinearColor(1.f,.45f,.05f,1.f));
			DrawSolidOpening(X,Y,Detection.LeftCenter,Detection.LeftExtent,Color); DrawSolidOpening(X,Y,Detection.RightCenter,Detection.RightExtent,Color);
			DrawSolidOpening(DepthX,DepthY,Detection.LeftCenter,Detection.LeftExtent,Color); DrawSolidOpening(DepthX,DepthY,Detection.RightCenter,Detection.RightExtent,Color);
			DrawText(Detection.bControlEligible?TEXT("verified RGB-D target"):TEXT("candidate only: automatic control held"),Color,X+8.f,Y+82.f,nullptr,.55f);
		}
		else
		{
			// Unverified components are orange, never yellow.
			for (const FVisionCandidateDebug& Candidate : Forklift->GetVisionCandidates()) if (!Candidate.bSelected) DrawSolidOpening(X,Y,Candidate.Center,Candidate.Extent,FLinearColor(1.f,.25f,.05f,1.f));
			const FOpeningDetection& Previous=Forklift->GetLastTrackedOpeningDetection();
			if (Previous.bValid)
			{
				const FLinearColor PreviousColor(.55f,.65f,.75f,1.f);
				DrawDashedOpening(X,Y,Previous.LeftCenter,Previous.LeftExtent,PreviousColor); DrawDashedOpening(X,Y,Previous.RightCenter,Previous.RightExtent,PreviousColor);
				DrawText(TEXT("previous observation (not current target)"),PreviousColor,X+8.f,Y+82.f,nullptr,.55f);
			}
		}
	}
	}
	DrawNavigationPanel();
	// Draw last so the optional RGB-D preview cannot cover load telemetry.
	if (bShowDiagnostics)
	{
		DrawRect(FLinearColor(.015f, .025f, .04f, .92f), PhysicsPanelX, PhysicsPanelY, PhysicsPanelWidth, 128.f);
		DrawText(TEXT("하중 / Chaos 물리 상태"), FLinearColor(0.f, .85f, 1.f), PhysicsPanelX + 10.f, PhysicsPanelY + 8.f, nullptr, .82f);
		DrawText(FString::Printf(TEXT("지지 하중: %.0f kg  |  속도: %.0f%%"), Forklift->GetSupportedLoadKg(), Forklift->GetCurrentDriveSpeedMultiplier() * 100.f), FLinearColor::White, PhysicsPanelX + 10.f, PhysicsPanelY + 34.f, nullptr, .66f);
		DrawText(FString::Printf(TEXT("표면 마찰: %.2f  |  충돌: %s"), Forklift->GetActiveLoadFriction(), *Forklift->GetActiveLoadCollisionStatus()), FLinearColor::White, PhysicsPanelX + 10.f, PhysicsPanelY + 54.f, nullptr, .60f);
		DrawText(TEXT("질량/마찰/감쇠: C++ Chaos 적용"), FLinearColor(.65f, .9f, .7f), PhysicsPanelX + 10.f, PhysicsPanelY + 78.f, nullptr, .60f);
		DrawText(TEXT("포크가 실제 지지할 때만 하중 반영"), FLinearColor(.75f, .8f, .9f), PhysicsPanelX + 10.f, PhysicsPanelY + 98.f, nullptr, .56f);
	}
	if (const AForkliftPlayerController* Controller = Cast<AForkliftPlayerController>(PlayerOwner); Controller && Controller->IsSelectionMapVisible())
	{
		const FBox2D Rect = AForkliftPlayerController::SelectionMapRect(Canvas->SizeX, Canvas->SizeY);
		DrawRect(FLinearColor(.015f, .025f, .04f, .95f), Rect.Min.X, Rect.Min.Y, Rect.GetSize().X, Rect.GetSize().Y);
		DrawText(TEXT("Target selection (Tab to close)"), FLinearColor::White, Rect.Min.X + 8.f, Rect.Min.Y + 8.f, nullptr, .8f);
		const auto DrawOutline = [this](const FVector2D& A, const FVector2D& B, const FLinearColor& Color)
		{
			DrawLine(A.X, A.Y, B.X, A.Y, Color, 1.f); DrawLine(B.X, A.Y, B.X, B.Y, Color, 1.f);
			DrawLine(B.X, B.Y, A.X, B.Y, Color, 1.f); DrawLine(A.X, B.Y, A.X, A.Y, Color, 1.f);
		};
		struct FMapTargetStack { FVector2D Center; FVector2D WorldCenter; int32 Count = 0; };
		TArray<FMapTargetStack> TargetStacks;
		// Draw structures first so their outlines cannot obscure pallet targets.
		for (int32 Pass = 0; Pass < 2; ++Pass) for (TActorIterator<AActor> It(GetWorld()); It; ++It)
		{
			AActor* Actor = *It;
			const bool bTarget = Actor->IsA<APallet>() || Actor->IsA<AWoodPallet>();
			if ((Pass == 0 && (bTarget || !Actor->IsA<AStaticMeshActor>())) || (Pass == 1 && !bTarget)) continue;
			if (const AWoodPallet* Wood = Cast<AWoodPallet>(Actor); Wood && Wood->IsPlacementPreview()) continue;
			FVector Center, Extent; Actor->GetActorBounds(true, Center, Extent);
			if (Extent.IsNearlyZero()) continue;
			const FVector2D A = Controller->SelectionMapWorldToScreen(Center + FVector(-Extent.X, -Extent.Y, 0.f), Canvas->SizeX, Canvas->SizeY);
			const FVector2D B = Controller->SelectionMapWorldToScreen(Center + FVector(Extent.X, Extent.Y, 0.f), Canvas->SizeX, Canvas->SizeY);
			const FVector2D Min(FMath::Min(A.X, B.X), FMath::Min(A.Y, B.Y));
			const FVector2D Max(FMath::Max(A.X, B.X), FMath::Max(A.Y, B.Y));
			if (Max.X < Rect.Min.X || Min.X > Rect.Max.X || Max.Y < Rect.Min.Y || Min.Y > Rect.Max.Y) continue;
			const FVector2D ClippedMin(FMath::Clamp(Min.X, Rect.Min.X, Rect.Max.X), FMath::Clamp(Min.Y, Rect.Min.Y, Rect.Max.Y));
			const FVector2D ClippedMax(FMath::Clamp(Max.X, Rect.Min.X, Rect.Max.X), FMath::Clamp(Max.Y, Rect.Min.Y, Rect.Max.Y));
			DrawOutline(ClippedMin, ClippedMax, bTarget ? (Controller->GetSelectedWorkTarget() == Actor ? FLinearColor::Yellow : FLinearColor::Green) : FLinearColor::White);
			if (bTarget)
			{
				const FVector2D P = Controller->SelectionMapWorldToScreen(Center, Canvas->SizeX, Canvas->SizeY);
				const FVector2D WorldCenter(Center.X, Center.Y);
				FMapTargetStack* Stack = TargetStacks.FindByPredicate([&WorldCenter](const FMapTargetStack& Item) { return FVector2D::Distance(Item.WorldCenter, WorldCenter) <= 1.f; });
				if (!Stack) { FMapTargetStack NewStack; NewStack.Center = P; NewStack.WorldCenter = WorldCenter; TargetStacks.Add(NewStack); Stack = &TargetStacks.Last(); }
				++Stack->Count;
			}
		}
		// Vertically stacked pallets have the same top-view outline. Show their
		// count explicitly; clicking the outline still opens every matching pallet.
		for (const FMapTargetStack& Stack : TargetStacks) if (Stack.Count > 1 && Rect.IsInside(Stack.Center))
		{
			const FString Count = FString::Printf(TEXT("x%d"), Stack.Count);
			DrawText(Count, FLinearColor::Green, FMath::Clamp(Stack.Center.X + 3.f, Rect.Min.X, Rect.Max.X - 20.f), FMath::Clamp(Stack.Center.Y - 12.f, Rect.Min.Y, Rect.Max.Y - 12.f), nullptr, .6f);
		}
		const FVector2D Truck = Controller->SelectionMapWorldToScreen(Forklift->GetActorLocation(), Canvas->SizeX, Canvas->SizeY);
		const FVector Forward = Forklift->GetActorForwardVector();
		if (Rect.IsInside(Truck))
		{
			DrawRect(FLinearColor::Yellow, Truck.X - 3.f, Truck.Y - 3.f, 6.f, 6.f);
			DrawLine(Truck.X, Truck.Y, Truck.X + Forward.Y * 16.f, Truck.Y - Forward.X * 16.f, FLinearColor::Yellow, 2.f);
		}
		const auto& Candidates = Controller->GetSelectionMapCandidates();
		for (int32 Index = 0; Index < Candidates.Num(); ++Index)
		{
			const AActor* Target = Candidates[Index].Get();
			if (!Target) continue;
			const FBox2D Button = AForkliftPlayerController::SelectionCandidateRect(Canvas->SizeX, Canvas->SizeY, Index);
			DrawRect(FLinearColor(.04f, .16f, .12f, .96f), Button.Min.X, Button.Min.Y, Button.GetSize().X, Button.GetSize().Y);
			DrawText(FString::Printf(TEXT("%d. %s (Z %.0f cm)"), Index + 1, *Target->GetName(), Target->GetActorLocation().Z), FLinearColor::White, Button.Min.X + 5.f, Button.Min.Y + 4.f, nullptr, .6f);
		}
	}
	DrawBatteryPanel();
}
