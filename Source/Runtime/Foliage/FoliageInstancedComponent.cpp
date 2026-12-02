#include "EnginePCH.h"
#include "Foliage/FoliageInstancedComponent.h"
#include "Foliage/InstancedFoliageActor.h"

#include "Math/Frustum.h"
#include "Render/Mesh.h"
#include "Render/RenderPacket.h"
#include "Render/RenderResourceManager.h"

AInstancedFoliageActor* UFoliageInstancedComponent::GetFoliageActor() const
{
	return Cast<AInstancedFoliageActor>(GetOwner());
}

FBox UFoliageInstancedComponent::CalcLocalBounds() const
{
	if (const AInstancedFoliageActor* Foliage = GetFoliageActor())
		return Foliage->GetInstancesBounds();
	return Super::CalcLocalBounds();
}

void UFoliageInstancedComponent::SubmitToRenderQueue(FRenderQueue& RenderQueue, const FViewContext& ViewContext)
{
	// 그림자 패스는 프록시 하나에 행렬 하나만 받는다 (InstancedFoliageActor.h 알려진 한계)
	if (ViewContext.bShadowPass)
		return;

	LastDrawnInstances = 0;
	const AInstancedFoliageActor* Foliage = GetFoliageActor();
	if (!Foliage)
		return;

	const TArray<FFoliageType>& Types = Foliage->GetFoliageTypes();
	const TArray<AInstancedFoliageActor::FTypeCache>& Cache = Foliage->GetDrawCache();
	const FFrustumPlanes Frustum = ExtractFrustumPlanes(ViewContext.ViewProjection);
	const FVector Camera = ViewContext.CameraPosition;

	for (int32 TypeIndex = 0; TypeIndex < Cache.Num() && TypeIndex < Types.Num(); ++TypeIndex)
	{
		const AInstancedFoliageActor::FTypeCache& TypeCache = Cache[TypeIndex];
		UStaticMesh* Mesh = TypeCache.Mesh;
		if (!Mesh || TypeCache.WorldMatrices.IsEmpty() || !Mesh->GetVertexBuffer(0) || !Mesh->GetIndexBuffer(0))
			continue;

		// 1) 거리 컬링 (구 표면까지의 거리)  2) 절두체 컬링 (구를 감싸는 AABB)
		const float CullDistance = Types[TypeIndex].CullDistance * CmToWorld;
		TArray<FMeshParticleInstanceVertex>& Visible = RenderQueue.AllocateMeshParticleInstances();
		Visible.Reserve(TypeCache.WorldMatrices.Num());
		for (int32 Index = 0; Index < TypeCache.WorldMatrices.Num(); ++Index)
		{
			const FVector4& Sphere = TypeCache.Spheres[Index];
			const FVector Center(Sphere.X, Sphere.Y, Sphere.Z);
			if (CullDistance > 0.0f)
			{
				const float Reach = CullDistance + Sphere.W;
				const FVector Delta = Center - Camera;
				if (Delta.Dot(Delta) > Reach * Reach)
					continue;
			}
			if (!IsAABBInFrustum(FAABB{ Center, FVector(Sphere.W, Sphere.W, Sphere.W) }, Frustum))
				continue;

			FMeshParticleInstanceVertex Instance{ FLinearColor(1.0f, 1.0f, 1.0f, 1.0f) };
			const FMatrix& World = TypeCache.WorldMatrices[Index];
			for (int32 Column = 0; Column < 3; ++Column)
				Instance.Transform[Column] = World.GetColumn(Column);
			Visible.Add(Instance);
		}
		if (Visible.IsEmpty())
			continue;
		LastDrawnInstances += Visible.Num();

		// 섹션(머티리얼)마다 패킷 하나. 섹션들은 같은 인스턴스 스트림을 함께 쓴다
		const FVertexFactory* Factory = RenderQueue.AllocateMeshParticleFactory(
			Mesh->GetVertexBuffer(0), Mesh->GetIndexBuffer(0), { Visible.GetData(), static_cast<size_t>(Visible.Num()) });
		for (const FStaticMeshSection& Section : Mesh->GetMeshData().Sections)
		{
			UMaterialInterface* Material = Mesh->GetMaterial(Section.MaterialSlotIndex);
			if (!Material || Section.IndexCount == 0)
				continue;
			// 반투명은 인스턴스마다 정렬해야 해서 인스턴싱하지 않는다. Foliage는 불투명만 그린다
			if (Material->PSOType != EPSOType::StaticMesh_Opaque)
				continue;
			FRenderPacket& Packet = RenderQueue.AddDefaulted_GetRef();
			Packet.Mesh = Mesh;   // 인스턴싱 변형 셰이더가 없는 패스의 대체 경로(인스턴스마다 Local)가 쓴다
			Packet.VertexFactory = Factory;
			Packet.Material = Material;
			Packet.StartIndex = Section.StartIndex;
			Packet.IndexCount = Section.IndexCount;
		}
	}
}
