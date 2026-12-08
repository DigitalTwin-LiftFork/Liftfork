#include "Forklift/ForkliftPlayerController.h"
#include "Forklift/AutomatedForklift.h"
#include "Forklift/WoodPallet.h"
#include "Forklift/Pallet.h"
#include "EngineUtils.h"
#include "Engine/StaticMeshActor.h"
#include "Components/PrimitiveComponent.h"
#include "Components/BoxComponent.h"
#include "Engine/World.h"
#include "Engine/OverlapResult.h"
#include "Engine/EngineTypes.h"
#include "DrawDebugHelpers.h"
#include "InputCoreTypes.h"

AForkliftPlayerController::AForkliftPlayerController()
{
	bShowMouseCursor = true;
	bEnableClickEvents = true;
	bEnableMouseOverEvents = false;
}

void AForkliftPlayerController::SetupInputComponent()
{
	Super::SetupInputComponent();
	InputComponent->BindKey(EKeys::LeftMouseButton, IE_Pressed, this, &AForkliftPlayerController::ClickAutoPickupButton);
	InputComponent->BindKey(EKeys::LeftMouseButton, IE_Released, this, &AForkliftPlayerController::ReleaseSelectionMapPointer);
}

FBox2D AForkliftPlayerController::SelectionMapRect(float Width, float Height)
{
	const float Size = FMath::Max(1.f, FMath::Min3(360.f, Width - 40.f, Height - 40.f));
	const FVector2D Min(Width - Size - 20.f, 20.f);
	return FBox2D(Min, Min + FVector2D(Size, Size));
}

FVector2D AForkliftPlayerController::SelectionMapWorldToScreen(const FVector& WorldLocation, float Width, float Height) const
{
	const FBox2D Rect = SelectionMapRect(Width, Height);
	const FVector2D Delta(WorldLocation.X - SelectionMapWorldCenter.X, WorldLocation.Y - SelectionMapWorldCenter.Y);
	const float Scale = Rect.GetSize().X / FMath::Max(1.f, SelectionMapWorldSpanCm);
	return Rect.GetCenter() + FVector2D(Delta.Y * Scale, -Delta.X * Scale);
}

FBox2D AForkliftPlayerController::SelectionCandidateRect(float Width, float Height, int32 Index)
{
	const FBox2D Rect = SelectionMapRect(Width, Height);
	const float Top = Rect.Max.Y + 8.f + Index * 27.f;
	return FBox2D(FVector2D(Rect.Min.X, Top), FVector2D(Rect.Max.X, Top + 24.f));
}

void AForkliftPlayerController::ToggleSelectionMap()
{
	bSelectionMapVisible = !bSelectionMapVisible;
	SelectionMapCandidates.Reset();
	if (bSelectionMapVisible && GetWorld())
	{
		FBox Bounds(ForceInit);
		for (TActorIterator<AActor> It(GetWorld()); It; ++It)
		{
			AActor* Actor = *It;
			if (!Actor->IsA<AStaticMeshActor>() && !Actor->IsA<APallet>() && !Actor->IsA<AWoodPallet>()) continue;
			FVector Center, Extent; Actor->GetActorBounds(true, Center, Extent);
			if (Extent.IsNearlyZero() || Extent.X > 50000.f || Extent.Y > 50000.f) continue;
			Bounds += Center - Extent; Bounds += Center + Extent;
		}
		if (Bounds.IsValid)
		{
			const FVector Center = Bounds.GetCenter(), Size = Bounds.GetSize();
			SelectionMapWorldCenter = FVector2D(Center.X, Center.Y);
			SelectionMapWorldSpanCm = FMath::Max(500.f, FMath::Max(Size.X, Size.Y) * 1.08f);
			SelectionMapBaseSpanCm = SelectionMapWorldSpanCm;
		}
	}
	UE_LOG(LogTemp, Log, TEXT("[R16HD_SELECTION_MAP] Tab: %s"), bSelectionMapVisible ? TEXT("open") : TEXT("closed"));
}

bool AForkliftPlayerController::ZoomSelectionMap(float WheelDelta)
{
	if (!bSelectionMapVisible || FMath::IsNearlyZero(WheelDelta)) return false;
	float X, Y; int32 W, H; GetViewportSize(W, H);
	if (!GetMousePosition(X, Y)) return false;
	const FBox2D Rect = SelectionMapRect(W, H);
	const FVector2D Mouse(X, Y);
	if (!Rect.IsInside(Mouse)) return false;
	const FVector2D Offset = Mouse - Rect.GetCenter();
	const float OldSpan = SelectionMapWorldSpanCm;
	const float NewSpan = FMath::Clamp(OldSpan * FMath::Pow(.8f, WheelDelta), FMath::Min(200.f, SelectionMapBaseSpanCm), SelectionMapBaseSpanCm * 2.f);
	const float Delta = (OldSpan - NewSpan) / Rect.GetSize().X;
	SelectionMapWorldCenter += FVector2D(-Offset.Y * Delta, Offset.X * Delta);
	SelectionMapWorldSpanCm = NewSpan;
	SelectionMapCandidates.Reset();
	return true;
}

void AForkliftPlayerController::ReleaseSelectionMapPointer()
{
	if (!bSelectionMapPointerDown) return;
	bSelectionMapPointerDown = false;
	float X, Y; int32 W, H; GetViewportSize(W, H);
	if (!bSelectionMapDragging && bSelectionMapVisible && GetMousePosition(X, Y)) SelectSelectionMapAt(FVector2D(X, Y), W, H);
	bSelectionMapDragging = false;
}

void AForkliftPlayerController::SelectSelectionMapAt(const FVector2D& MousePosition, int32 ViewX, int32 ViewY)
{
	SelectionMapCandidates.Reset();
	for (TActorIterator<AActor> It(GetWorld()); It; ++It)
	{
		AActor* Candidate = *It;
		if (!Candidate->IsA<APallet>() && !Candidate->IsA<AWoodPallet>()) continue;
		if (const AWoodPallet* Wood = Cast<AWoodPallet>(Candidate); Wood && Wood->IsPlacementPreview()) continue;
		FVector Center, Extent; Candidate->GetActorBounds(true, Center, Extent);
		if (Extent.IsNearlyZero()) continue;
		const FVector2D A = SelectionMapWorldToScreen(Center + FVector(-Extent.X, -Extent.Y, 0.f), ViewX, ViewY);
		const FVector2D B = SelectionMapWorldToScreen(Center + FVector(Extent.X, Extent.Y, 0.f), ViewX, ViewY);
		const FBox2D HitBox(FVector2D(FMath::Min(A.X,B.X)-4.f, FMath::Min(A.Y,B.Y)-4.f), FVector2D(FMath::Max(A.X,B.X)+4.f, FMath::Max(A.Y,B.Y)+4.f));
		if (HitBox.IsInside(MousePosition)) SelectionMapCandidates.Add(Candidate);
	}
	SelectionMapCandidates.Sort([](const TWeakObjectPtr<AActor>& A, const TWeakObjectPtr<AActor>& B) { return A.IsValid() && B.IsValid() && A->GetActorLocation().Z < B->GetActorLocation().Z; });
	if (SelectionMapCandidates.Num() == 1) { SelectWorkTarget(SelectionMapCandidates[0].Get()); SelectionMapCandidates.Reset(); }
}

void AForkliftPlayerController::SelectWorkTarget(AActor* Target)
{
	if (!Target || (!Target->IsA<APallet>() && !Target->IsA<AWoodPallet>())) return;
	AAutomatedForklift* Forklift = Cast<AAutomatedForklift>(GetPawn());
	if (!Forklift || (Forklift->GetAutoPickupState() > EAutoPickupState::Idle && Forklift->GetAutoPickupState() < EAutoPickupState::Complete))
	{
		WoodPalletPlacementStatus = TEXT("작업 중에는 새 대상을 선택할 수 없습니다");
		return;
	}
	if (AWoodPallet* Old = Cast<AWoodPallet>(SelectedWorkTarget.Get())) Old->SetSelectedDebug(false);
	SelectedWorkTarget = Target;
	if (AWoodPallet* Wood = Cast<AWoodPallet>(Target)) Wood->SetSelectedDebug(true);
	const bool bStarted = Forklift->StartNavigationToSelectedPallet(Target);
	WoodPalletPlacementStatus = bStarted ? FString::Printf(TEXT("선택: %s — 삽입면 앞으로 자동 이동"), *GetNameSafe(Target)) : Forklift->GetNavigationStatus();
	UE_LOG(LogTemp, Log, TEXT("[R16HD_TARGET_SELECT] actor=%s location=%s"), *GetNameSafe(Target), *Target->GetActorLocation().ToString());
}

void AForkliftPlayerController::ClickAutoPickupButton()
{
	float MouseX = 0.f, MouseY = 0.f; int32 ViewX = 0, ViewY = 0;
	GetViewportSize(ViewX, ViewY);
	const bool bHasMouse = GetMousePosition(MouseX, MouseY);
	if (bHasMouse && bSelectionMapVisible)
	{
		const FVector2D MousePosition(MouseX, MouseY);
		for (int32 Index = 0; Index < SelectionMapCandidates.Num(); ++Index)
		{
			if (SelectionCandidateRect(ViewX, ViewY, Index).IsInside(MousePosition)) { SelectWorkTarget(SelectionMapCandidates[Index].Get()); SelectionMapCandidates.Reset(); return; }
		}
		if (!SelectionMapRect(ViewX, ViewY).IsInside(MousePosition)) return;
		bSelectionMapPointerDown = true; bSelectionMapDragging = false;
		SelectionMapPointerStart = SelectionMapPointerPrevious = MousePosition;
		return;
	}
	if (bHasMouse)
	{
		const FVector2D MousePosition(MouseX, MouseY);
		if (AAutomatedForklift* Forklift = Cast<AAutomatedForklift>(GetPawn()); Forklift && Forklift->RackMenuZone != INDEX_NONE)
		{
			for (int32 Slot = 0; Slot <= AAutomatedForklift::RackSlotCount; ++Slot)
			{
				if (!AAutomatedForklift::RackMenuButtonRect(ViewX, ViewY, Slot).IsInside(MousePosition)) continue;
				if (Slot < AAutomatedForklift::RackSlotCount) Forklift->RackMenuSlot = Slot;
				else if (Forklift->RackMenuSlot != INDEX_NONE) { const int32 Zone = Forklift->RackMenuZone; Forklift->RackMenuZone = INDEX_NONE; Forklift->GoToStation(Zone, Forklift->RackMenuSlot); }
				return;
			}
		}
		for (int32 Index = 0; Index < AAutomatedForklift::WorkStationCount; ++Index)
		{
			if (!AAutomatedForklift::WorkStationButtonRect(ViewY, Index).IsInside(MousePosition)) continue;
			if (AAutomatedForklift* Forklift = Cast<AAutomatedForklift>(GetPawn())) { Forklift->RackMenuZone = Forklift->RackMenuZone == Index ? INDEX_NONE : Index; Forklift->RackMenuSlot = INDEX_NONE; }
			return;
		}
	}
	if (bHasMouse && MouseY >= ViewY - 72.f && MouseY <= ViewY - 24.f && MouseX >= 530.f && MouseX <= 750.f)
	{
		ToggleSelectionMap();
		return;
	}
	if (bHasMouse && MouseY >= ViewY - 72.f && MouseY <= ViewY - 24.f && MouseX >= 760.f && MouseX <= 980.f)
	{
		if (AAutomatedForklift* Forklift = Cast<AAutomatedForklift>(GetPawn())) Forklift->ToggleFleetOperation();
		return;
	}
	if (bHasMouse && AAutomatedForklift::NavigationButtonRect(ViewY).IsInside(FVector2D(MouseX,MouseY)))
	{
		if (AAutomatedForklift* Forklift=Cast<AAutomatedForklift>(GetPawn()))
		{
			if (ActiveWoodPallet) CancelWoodPalletPlacement();
			Forklift->ToggleNavigation();
		}
		return;
	}
	if (bHasMouse && AAutomatedForklift::SlamMapRect(ViewY).IsInside(FVector2D(MouseX,MouseY)))
	{
		if (AAutomatedForklift* Forklift=Cast<AAutomatedForklift>(GetPawn()))
		{
			if (ActiveWoodPallet) CancelWoodPalletPlacement();
			Forklift->SetNavigationGoalFromMapScreen(FVector2D(MouseX,MouseY),static_cast<float>(ViewY));
		}
		return;
	}
	const bool bInsideAutoButton = bHasMouse && MouseX >= 24.f && MouseX <= 264.f && MouseY >= ViewY - 72.f && MouseY <= ViewY - 24.f;
	const bool bInsideWoodButton = bHasMouse && MouseX >= 274.f && MouseX <= 514.f && MouseY >= ViewY - 72.f && MouseY <= ViewY - 24.f;
	UE_LOG(LogTemp, Warning, TEXT("[R16HD_UI] controller=%s viewport=%dx%d mouse=(%.0f,%.0f) valid=%d auto=%d wood=%d pawn=%s"), *GetName(), ViewX, ViewY, MouseX, MouseY, bHasMouse, bInsideAutoButton, bInsideWoodButton, *GetNameSafe(GetPawn()));
	if (bInsideAutoButton) { if (AAutomatedForklift* Forklift = Cast<AAutomatedForklift>(GetPawn())) Forklift->NotifyAutoPickupButtonClick(true, FVector2D(MouseX, MouseY)); return; }
	if (bInsideWoodButton) return;
	if (ActiveWoodPallet) return;
	if (AAutomatedForklift* Forklift = Cast<AAutomatedForklift>(GetPawn()))
	{
		if (Forklift->GetAutoPickupState() == EAutoPickupState::Detecting || Forklift->GetAutoPickupState() == EAutoPickupState::Aligning || Forklift->GetAutoPickupState() == EAutoPickupState::Inserting || Forklift->GetAutoPickupState() == EAutoPickupState::Lifting)
		{
			WoodPalletPlacementStatus = TEXT("자동 집기 실행 중에는 기존 목재 파레트를 이동할 수 없음");
			return;
		}
	}
	FHitResult Hit; if (GetHitResultUnderCursorByChannel(UEngineTypes::ConvertToTraceType(ECC_Visibility), false, Hit)) SelectWorkTarget(Hit.GetActor());
}

void AForkliftPlayerController::BeginOrSelectWoodPallet()
{
	if (ActiveWoodPallet) { WoodPalletPlacementStatus = TEXT("이미 배치 중 — 좌클릭 확정 또는 Esc 취소"); return; }
	AAutomatedForklift* Forklift = Cast<AAutomatedForklift>(GetPawn());
	if (Forklift && (Forklift->GetAutoPickupState() == EAutoPickupState::Detecting || Forklift->GetAutoPickupState() == EAutoPickupState::Aligning || Forklift->GetAutoPickupState() == EAutoPickupState::Inserting || Forklift->GetAutoPickupState() == EAutoPickupState::Lifting)) { WoodPalletPlacementStatus = TEXT("자동 집기 실행 중에는 배치 불가"); return; }
	FActorSpawnParameters Params; Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::AlwaysSpawn;
	ActiveWoodPallet = GetWorld()->SpawnActor<AWoodPallet>(AWoodPallet::StaticClass(), FVector(0.f, 0.f, -10000.f), FRotator::ZeroRotator, Params);
	if (!ActiveWoodPallet) { WoodPalletPlacementStatus = TEXT("목재 파레트 생성 실패"); return; }
	bWoodPalletIsNew = true; bIgnoreNextPlacementRelease = true; ActiveWoodPallet->SetPlacementPreview(true); WoodPalletPlacementStatus = TEXT("목재 파레트 미리보기 — 바닥을 가리킨 뒤 좌클릭");
}

void AForkliftPlayerController::PlayerTick(float DeltaTime)
{
	Super::PlayerTick(DeltaTime); UpdateWoodPalletPlacement();
	if (bSelectionMapPointerDown && bSelectionMapVisible)
	{
		float X, Y; int32 W, H; GetViewportSize(W, H);
		if (GetMousePosition(X, Y))
		{
			const FVector2D Now(X, Y);
			if (!bSelectionMapDragging && FVector2D::Distance(Now, SelectionMapPointerStart) >= 4.f) bSelectionMapDragging = true;
			if (bSelectionMapDragging)
			{
				const FVector2D Delta = Now - SelectionMapPointerPrevious;
				const float CmPerPixel = SelectionMapWorldSpanCm / SelectionMapRect(W, H).GetSize().X;
				SelectionMapWorldCenter += FVector2D(Delta.Y * CmPerPixel, -Delta.X * CmPerPixel);
				SelectionMapCandidates.Reset();
			}
			SelectionMapPointerPrevious = Now;
		}
	}
}
void AForkliftPlayerController::UpdateWoodPalletPlacement()
{
	if (!ActiveWoodPallet) return;
	FHitResult Hit; if (!GetHitResultUnderCursorByChannel(UEngineTypes::ConvertToTraceType(ECC_Visibility), false, Hit)) { bWoodPalletPositionValid = false; WoodPalletPlacementStatus = TEXT("배치 중 — 바닥 표면을 찾지 못함"); return; }
	PlacementGroundComponent = Hit.GetComponent();
	FVector Location = Hit.ImpactPoint; Location.Z += ActiveWoodPallet->GetBaseHeightCm(); ActiveWoodPallet->SetActorLocation(Location, false, nullptr, ETeleportType::TeleportPhysics);
	bWoodPalletPositionValid = IsWoodPalletPositionValid(ActiveWoodPallet, Hit.GetComponent());
	WoodPalletPlacementStatus = bWoodPalletPositionValid ? TEXT("배치 중 — 배치 가능 (좌클릭 확정)") : TEXT("배치 중 — 장애물과 겹쳐 배치 불가");
	const FColor Color = bWoodPalletPositionValid ? FColor::Green : FColor::Red;
	DrawDebugBox(GetWorld(), ActiveWoodPallet->GetActorLocation() + FVector(0, 0, AWoodPallet::HeightCm() * .5f), FVector(AWoodPallet::LengthCm() * .5f, AWoodPallet::WidthCm() * .5f, AWoodPallet::HeightCm() * .5f), Color, false, 0.f, 0, 2.f);
}
bool AForkliftPlayerController::IsWoodPalletPositionValid(AWoodPallet* Pallet, UPrimitiveComponent* GroundComponent) const
{
	if (!Pallet) return false; FCollisionQueryParams Params(SCENE_QUERY_STAT(WoodPalletPlacement), false, Pallet); if (GroundComponent) Params.AddIgnoredComponent(GroundComponent);
	FCollisionObjectQueryParams Objects(FCollisionObjectQueryParams::AllObjects);
	for (UBoxComponent* Shape : Pallet->GetCollisionShapes()) { TArray<FOverlapResult> Results; if (GetWorld()->OverlapMultiByObjectType(Results, Shape->GetComponentLocation(), Shape->GetComponentQuat(), Objects, FCollisionShape::MakeBox(Shape->GetScaledBoxExtent()), Params)) for (const FOverlapResult& Result : Results) if (Result.GetActor() != Pallet && Result.GetComponent() != GroundComponent) return false; }
	return true;
}
void AForkliftPlayerController::EndWoodPalletPlacement()
{
	if (!ActiveWoodPallet) return;
	if (bIgnoreNextPlacementRelease) { bIgnoreNextPlacementRelease = false; return; }
	if (bWoodPalletPositionValid) { ActiveWoodPallet->SetSelectedDebug(false); ActiveWoodPallet->FinalizePlacement(); WoodPalletPlacementStatus = TEXT("목재 파레트 배치 완료"); ActiveWoodPallet = nullptr; }
	else if (bWoodPalletIsNew) { ActiveWoodPallet->Destroy(); ActiveWoodPallet = nullptr; WoodPalletPlacementStatus = TEXT("잘못된 위치 — 새 파레트 생성 취소"); }
	else { ActiveWoodPallet->SetSelectedDebug(false); ActiveWoodPallet->SetActorTransform(SavedWoodPalletTransform, false, nullptr, ETeleportType::TeleportPhysics); ActiveWoodPallet->FinalizePlacement(); ActiveWoodPallet = nullptr; WoodPalletPlacementStatus = TEXT("잘못된 위치 — 기존 파레트 원위치 복귀"); }
}
void AForkliftPlayerController::CancelWoodPalletPlacement()
{
	if (!ActiveWoodPallet) return;
	if (bWoodPalletIsNew) { ActiveWoodPallet->Destroy(); WoodPalletPlacementStatus = TEXT("새 목재 파레트 배치 취소"); }
	else { ActiveWoodPallet->SetSelectedDebug(false); ActiveWoodPallet->SetActorTransform(SavedWoodPalletTransform, false, nullptr, ETeleportType::TeleportPhysics); ActiveWoodPallet->FinalizePlacement(); WoodPalletPlacementStatus = TEXT("기존 목재 파레트 배치 취소 — 원위치 복귀"); }
	ActiveWoodPallet = nullptr; bIgnoreNextPlacementRelease = false;
}

void AForkliftPlayerController::OnPossess(APawn* InPawn)
{
	Super::OnPossess(InPawn);
	// The pawn's UCameraComponent becomes the active view target; no template camera can take control.
	SetViewTarget(InPawn);
}
