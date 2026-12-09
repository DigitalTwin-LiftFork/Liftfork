// Dedicated controller for the C++ forklift simulation. No template click-to-move bindings.
#pragma once

#include "CoreMinimal.h"
#include "GameFramework/PlayerController.h"
#include "ForkliftPlayerController.generated.h"

UCLASS()
class DIGITALTWIN_API AForkliftPlayerController : public APlayerController
{
	GENERATED_BODY()

public:
	AForkliftPlayerController();
	virtual void OnPossess(APawn* InPawn) override;
	virtual void SetupInputComponent() override;
	virtual void PlayerTick(float DeltaTime) override;
	bool IsWoodPalletPlacementActive() const { return ActiveWoodPallet != nullptr; }
	FString GetWoodPalletPlacementStatus() const { return WoodPalletPlacementStatus; }
	bool IsSelectionMapVisible() const { return bSelectionMapVisible; }
	AActor* GetSelectedWorkTarget() const { return SelectedWorkTarget.Get(); }
	static FBox2D SelectionMapRect(float Width, float Height);
	FVector2D SelectionMapWorldToScreen(const FVector& WorldLocation, float Width, float Height) const;
	const TArray<TWeakObjectPtr<AActor>>& GetSelectionMapCandidates() const { return SelectionMapCandidates; }
	static FBox2D SelectionCandidateRect(float Width, float Height, int32 Index);
	void ToggleSelectionMap();
	bool ZoomSelectionMap(float WheelDelta);
private:
	void PreviousForkliftView();
	void NextForkliftView();
	void CycleForkliftView(int32 Direction);
	void ClickAutoPickupButton();
	void ReleaseSelectionMapPointer();
	void SelectSelectionMapAt(const FVector2D& MousePosition, int32 ViewX, int32 ViewY);
	void SelectWorkTarget(AActor* Target);
	bool bSelectionMapVisible = false;
	FVector2D SelectionMapWorldCenter = FVector2D::ZeroVector;
	float SelectionMapWorldSpanCm = 3000.f;
	float SelectionMapBaseSpanCm = 3000.f;
	bool bSelectionMapPointerDown = false, bSelectionMapDragging = false;
	FVector2D SelectionMapPointerStart = FVector2D::ZeroVector, SelectionMapPointerPrevious = FVector2D::ZeroVector;
	TArray<TWeakObjectPtr<AActor>> SelectionMapCandidates;
	TWeakObjectPtr<AActor> SelectedWorkTarget;
	void BeginOrSelectWoodPallet();
	void EndWoodPalletPlacement();
	void CancelWoodPalletPlacement();
	void UpdateWoodPalletPlacement();
	bool IsWoodPalletPositionValid(class AWoodPallet* Pallet, UPrimitiveComponent* GroundComponent) const;
	TObjectPtr<class AWoodPallet> ActiveWoodPallet;
	FTransform SavedWoodPalletTransform;
	TWeakObjectPtr<UPrimitiveComponent> PlacementGroundComponent;
	bool bWoodPalletIsNew = false, bWoodPalletPositionValid = false, bIgnoreNextPlacementRelease = false;
	FString WoodPalletPlacementStatus = TEXT("목재 파레트 배치: 대기");
};
