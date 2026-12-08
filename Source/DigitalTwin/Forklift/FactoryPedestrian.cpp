#include "Forklift/FactoryPedestrian.h"
#include "Forklift/AutomatedForklift.h"
#include "Components/CapsuleComponent.h"
#include "Components/SkeletalMeshComponent.h"
#include "Components/StaticMeshComponent.h"
#include "Animation/AnimSequence.h"
#include "Engine/SkeletalMesh.h"
#include "Engine/StaticMeshActor.h"
#include "Engine/World.h"
#include "Engine/Engine.h"
#include "EngineUtils.h"
#include "UObject/ConstructorHelpers.h"

AFactoryPedestrian::AFactoryPedestrian()
{
	PrimaryActorTick.bCanEverTick = true;
	Collision = CreateDefaultSubobject<UCapsuleComponent>(TEXT("PedestrianCollision"));
	SetRootComponent(Collision);
	Collision->InitCapsuleSize(35.f, 92.f);
	Collision->SetCollisionProfileName(TEXT("BlockAllDynamic"));
	Collision->SetCollisionObjectType(ECC_WorldDynamic);
	Visual = CreateDefaultSubobject<USkeletalMeshComponent>(TEXT("WorkerVisual"));
	Visual->SetupAttachment(Collision);
	Visual->SetCollisionEnabled(ECollisionEnabled::NoCollision);
	Visual->SetRelativeLocation(FVector(0, 0, -92.f));
	Visual->SetRelativeRotation(FRotator(0, -90.f, 0));
	static ConstructorHelpers::FObjectFinder<USkeletalMesh> Mesh(TEXT("/Game/Characters/Mannequins/Meshes/SKM_Manny_Simple.SKM_Manny_Simple"));
	static ConstructorHelpers::FObjectFinder<UAnimSequence> Animation(TEXT("/Game/Characters/Mannequins/Anims/Unarmed/Walk/MF_Unarmed_Walk_Fwd.MF_Unarmed_Walk_Fwd"));
	if (Mesh.Succeeded()) Visual->SetSkeletalMesh(Mesh.Object);
	if (Animation.Succeeded()) Walk = Animation.Object;
}

void AFactoryPedestrian::BeginPlay()
{
	Super::BeginPlay();
	WalkSpeed = FMath::FRandRange(85.f, 115.f);
	WaitSeconds = FMath::FRandRange(.5f, 4.f);
	Destination = GetActorLocation();
	if (Walk) Visual->PlayAnimation(Walk, true);
	Visual->GlobalAnimRateScale = 0.f;
}

bool AFactoryPedestrian::ChooseDestination()
{
	FCollisionQueryParams Query(SCENE_QUERY_STAT(WorkerRoute), false, this);
	for (int32 Attempt = 0; Attempt < 24; ++Attempt)
	{
		const float Angle = FMath::FRandRange(-PI, PI);
		const FVector Candidate = GetActorLocation() + FVector(FMath::Cos(Angle), FMath::Sin(Angle), 0) * FMath::FRandRange(400.f, 1200.f);
		FHitResult Hit;
		if (GetWorld()->SweepSingleByChannel(Hit, GetActorLocation(), Candidate, FQuat::Identity,
			ECC_Visibility, FCollisionShape::MakeCapsule(40.f, 90.f), Query)) continue;
		bool bFloor = true;
		for (int32 Step = 1; Step <= 8; ++Step)
		{
			const FVector Sample = FMath::Lerp(GetActorLocation(), Candidate, Step / 8.f);
			if (!GetWorld()->LineTraceSingleByChannel(Hit, Sample, Sample - FVector(0, 0, 115.f), ECC_Visibility, Query) ||
				Hit.ImpactNormal.Z < .95f || FMath::Abs(Hit.ImpactPoint.Z - (GetActorLocation().Z - 92.f)) > 5.f)
			{ bFloor = false; break; }
		}
		if (bFloor) { Destination = Candidate; return true; }
	}
	return false;
}

void AFactoryPedestrian::Tick(float DeltaSeconds)
{
	Super::Tick(DeltaSeconds);
	Visual->GlobalAnimRateScale = 0.f;
	if (WaitSeconds > 0.f) { WaitSeconds -= DeltaSeconds; return; }
	if (FVector::DistSquared2D(GetActorLocation(), Destination) < FMath::Square(10.f))
	{
		ChooseDestination();
		WaitSeconds = FMath::FRandRange(1.f, 3.f);
		return;
	}
	for (TActorIterator<AAutomatedForklift> It(GetWorld()); It; ++It)
	{
		const FVector Offset = GetActorLocation() - It->GetActorLocation();
		// Let pedestrians leave the travel envelope while the truck is stopped.
		if (Offset.SizeSquared2D() < FMath::Square(500.f) &&
			FVector::DotProduct(Offset, It->GetActorForwardVector()) > 0.f &&
			FMath::Abs(FVector::DotProduct(Offset, It->GetActorRightVector())) > 180.f &&
			FMath::Abs(FVector::DotProduct(Offset, It->GetActorRightVector())) < 350.f &&
			It->IsNavigationActive())
			return;
	}
	const FVector Direction = (Destination - GetActorLocation()).GetSafeNormal2D();
	SetActorRotation(Direction.Rotation());
	FHitResult Hit;
	AddActorWorldOffset(Direction * FMath::Min(WalkSpeed * DeltaSeconds, FVector::Dist2D(GetActorLocation(), Destination)), true, &Hit);
	if (Hit.bBlockingHit) { Destination = GetActorLocation(); WaitSeconds = FMath::FRandRange(.5f, 2.f); }
	else Visual->GlobalAnimRateScale = WalkSpeed / 100.f;
}

void AFactoryPedestrian::ToggleWorkers(UWorld* World)
{
	if (!World) return;
	TArray<AFactoryPedestrian*> Existing;
	for (TActorIterator<AFactoryPedestrian> It(World); It; ++It) Existing.Add(*It);
	if (!Existing.IsEmpty()) { for (AFactoryPedestrian* Worker : Existing) Worker->Destroy(); return; }
	FBox Floor(ForceInit);
	for (TActorIterator<AStaticMeshActor> It(World); It; ++It)
		if (It->GetActorNameOrLabel().StartsWith(TEXT("Factory_Floor"))) { Floor = It->GetComponentsBoundingBox(); break; }
	if (!Floor.IsValid) { UE_LOG(LogTemp, Warning, TEXT("[FACTORY_WORKERS] Factory floor not found.")); return; }
	int32 Count = 0;
	for (int32 Attempt = 0; Attempt < 500 && Count < 5; ++Attempt)
	{
		const FVector Point(FMath::FRandRange(Floor.Min.X + 150.f, Floor.Max.X - 150.f),
			FMath::FRandRange(Floor.Min.Y + 150.f, Floor.Max.Y - 150.f), Floor.Max.Z + 94.f);
		FCollisionQueryParams Query(SCENE_QUERY_STAT(WorkerSpawn), false);
		FHitResult Hit;
		if (World->OverlapBlockingTestByChannel(Point, FQuat::Identity, ECC_Visibility, FCollisionShape::MakeCapsule(60.f, 92.f), Query)) continue;
		if (!World->LineTraceSingleByChannel(Hit, Point, Point - FVector(0, 0, 110.f), ECC_Visibility, Query) ||
			Hit.ImpactNormal.Z < .95f || FMath::Abs(Hit.ImpactPoint.Z - Floor.Max.Z) > 3.f) continue;
		FActorSpawnParameters Params;
		Params.SpawnCollisionHandlingOverride = ESpawnActorCollisionHandlingMethod::DontSpawnIfColliding;
		if (World->SpawnActor<AFactoryPedestrian>(Point, FRotator::ZeroRotator, Params)) ++Count;
	}
	UE_LOG(LogTemp, Display, TEXT("[FACTORY_WORKERS] Spawned %d/5 workers."), Count);
	if (GEngine) GEngine->AddOnScreenDebugMessage(-1, 4.f, FColor::Cyan, FString::Printf(TEXT("공장 작업자 %d명 보행 시작 / T: 제거"), Count));
}
