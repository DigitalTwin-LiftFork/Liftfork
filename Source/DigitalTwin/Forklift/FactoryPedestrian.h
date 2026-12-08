#pragma once
#include "CoreMinimal.h"
#include "GameFramework/Actor.h"
#include "FactoryPedestrian.generated.h"

class UCapsuleComponent;
class USkeletalMeshComponent;
class UAnimSequence;

UCLASS()
class DIGITALTWIN_API AFactoryPedestrian : public AActor
{
	GENERATED_BODY()
public:
	AFactoryPedestrian();
	virtual void BeginPlay() override;
	virtual void Tick(float DeltaSeconds) override;
	static void ToggleWorkers(UWorld* World);
private:
	bool ChooseDestination();
	UPROPERTY() TObjectPtr<UCapsuleComponent> Collision;
	UPROPERTY() TObjectPtr<USkeletalMeshComponent> Visual;
	UPROPERTY() TObjectPtr<UAnimSequence> Walk;
	FVector Destination = FVector::ZeroVector;
	float WaitSeconds = 0.f;
	float WalkSpeed = 100.f;
};
