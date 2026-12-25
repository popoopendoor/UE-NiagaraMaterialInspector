// Workaround for UE 5.3/5.4 ConcurrentLinearAllocator.h with MSVC 14.44+ (which ships <sanitizer/asan_interface.h> without __has_feature).
#if defined(_MSC_VER) && !defined(__clang__) && !defined(__has_feature)
#define __has_feature(x) 0
#endif

#include "Containers/Ticker.h"
#include "DetailCategoryBuilder.h"
#include "DetailLayoutBuilder.h"
#include "DetailWidgetRow.h"
#include "EditorSupportDelegates.h"
#include "Engine/Texture.h"
#include "FileHelpers.h"
#include "IDetailChildrenBuilder.h"
#include "IDetailCustomNodeBuilder.h"
#include "IDetailCustomization.h"
#include "IDetailPropertyRow.h"
#include "IPropertyTypeCustomization.h"
#include "IPropertyUtilities.h"
#include "MaterialEditor/DEditorMaterialLayersParameterValue.h"
#include "MaterialEditor/DEditorParameterValue.h"
#include "MaterialEditor/DEditorScalarParameterValue.h"
#include "MaterialEditor/DEditorTextureParameterValue.h"
#include "MaterialEditor/DEditorVectorParameterValue.h"
#include "MaterialEditor/MaterialEditorInstanceConstant.h"
#include "MaterialEditorModule.h"
#include "MaterialPropertyHelpers.h"
#include "Materials/Material.h"
#include "Materials/MaterialExpressionTextureSampleParameter.h"
#include "Materials/MaterialInstanceConstant.h"
#include "Misc/ConfigCacheIni.h"
#include "Misc/TransactionObjectEvent.h"
#include "NiagaraDecalRendererProperties.h"
#include "NiagaraEmitter.h"
#include "NiagaraMeshRendererProperties.h"
#include "NiagaraRibbonRendererProperties.h"
#include "NiagaraSpriteRendererProperties.h"
#include "NiagaraSystem.h"
#include "ObjectEditorUtils.h"
#include "PropertyCustomizationHelpers.h"
#include "PropertyEditorModule.h"
#include "PropertyHandle.h"
#include "RenderUtils.h"
#include "ThumbnailRendering/ThumbnailManager.h"
#include "UObject/ObjectSaveContext.h"
#include "UObject/Package.h"
#include "UObject/StrongObjectPtr.h"
#include "UObject/UObjectHash.h"
#include "Widgets/Images/SImage.h"
#include "Widgets/Input/SButton.h"
#include "Widgets/SBoxPanel.h"
#include "Widgets/Text/STextBlock.h"

namespace NiagaraMaterialInspector
{
constexpr TCHAR ExpandedSection[] = TEXT("NiagaraMaterialInspector.Expanded");
const FName MeshOverrideType(TEXT("NiagaraMeshMaterialOverride"));

bool GetExpanded(const FString& Key)
{
	bool bExpanded = false;
	GConfig->GetBool(ExpandedSection, *Key, bExpanded, GEditorPerProjectIni);
	return bExpanded;
}

void SetExpanded(const FString& Key, bool bExpanded)
{
	GConfig->SetBool(ExpandedSection, *Key, bExpanded, GEditorPerProjectIni);
	GConfig->Flush(false, GEditorPerProjectIni);
}

FString MakeSlotKey(const UNiagaraRendererProperties* Renderer, int32 SlotIndex)
{
	return FString::Printf(TEXT("%s.%s.%d"),
		*Renderer->GetOutermost()->GetName(),
		*Renderer->GetMergeId().ToString(),
		SlotIndex);
}

UMaterialInstanceConstant* GetMIC(const TSharedRef<IPropertyHandle>& Property)
{
	UObject* Obj = nullptr;
	Property->GetValue(Obj);
	return Cast<UMaterialInstanceConstant>(Obj);
}

bool UsesCustomPrimitiveData(const UMaterialInterface* Material, const UDEditorParameterValue* Param)
{
	if (!Material)
	{
		return false;
	}

	EMaterialParameterType Type;
	if (Param->IsA<UDEditorScalarParameterValue>())
	{
		Type = EMaterialParameterType::Scalar;
	}
	else if (Param->IsA<UDEditorVectorParameterValue>())
	{
		Type = EMaterialParameterType::Vector;
	}
	else
	{
		return false;
	}

	FMaterialParameterMetadata Meta;
	return Material->GetParameterDefaultValue(Type, Param->ParameterInfo, Meta)
		&& Meta.PrimitiveDataIndex != INDEX_NONE;
}

struct FEditorInstanceOwner
{
	TStrongObjectPtr<UMaterialEditorInstanceConstant> EditorInstance;
	FDelegateHandle PropertyChangedHandle;
	FDelegateHandle TransactedHandle;

	~FEditorInstanceOwner()
	{
		Reset();
	}

	void Reset()
	{
		if (PropertyChangedHandle.IsValid())
		{
			FCoreUObjectDelegates::OnObjectPropertyChanged.Remove(PropertyChangedHandle);
			PropertyChangedHandle.Reset();
		}
		if (TransactedHandle.IsValid())
		{
			FCoreUObjectDelegates::OnObjectTransacted.Remove(TransactedHandle);
			TransactedHandle.Reset();
		}
		if (EditorInstance.IsValid())
		{
			EditorInstance->SourceInstance = nullptr;
			EditorInstance->MarkAsGarbage();
			EditorInstance.Reset();
		}
	}

	UMaterialEditorInstanceConstant* Init(UMaterialInstanceConstant* MIC, TWeakPtr<IPropertyUtilities> WeakUtils)
	{
		Reset();
		UMaterialEditorInstanceConstant* Ed = NewObject<UMaterialEditorInstanceConstant>(
			GetTransientPackage(), NAME_None, RF_Transactional);
		Ed->bUseOldStyleMICEditorGroups = true;
		Ed->SetSourceInstance(MIC);
		EditorInstance.Reset(Ed);

		TWeakObjectPtr<UMaterialEditorInstanceConstant> WeakEd(Ed);
		PropertyChangedHandle = FCoreUObjectDelegates::OnObjectPropertyChanged.AddLambda(
			[WeakEd, WeakUtils](UObject* Object, FPropertyChangedEvent& Event)
			{
				UMaterialEditorInstanceConstant* EdPtr = WeakEd.Get();
				if (!EdPtr || !EdPtr->SourceInstance || !Object)
				{
					return;
				}
				if (Object->GetOuter() == EdPtr)
				{
					if (UDEditorParameterValue* Param = Cast<UDEditorParameterValue>(Object))
					{
						EdPtr->PostEditChangeProperty(Event);
						if (Param->IsStaticParameter() && Event.ChangeType != EPropertyChangeType::Interactive)
						{
							if (UMaterial* BaseMat = EdPtr->SourceInstance->GetMaterial())
							{
								IMaterialEditorModule::Get().GetVisibleMaterialParameters(BaseMat, EdPtr->SourceInstance, EdPtr->VisibleExpressions);
							}
							FEditorSupportDelegates::RedrawAllViewports.Broadcast();
							if (TSharedPtr<IPropertyUtilities> Utils = WeakUtils.Pin())
							{
								Utils->ForceRefresh();
							}
						}
					}
				}
			});

		TransactedHandle = FCoreUObjectDelegates::OnObjectTransacted.AddLambda(
			[WeakEd](UObject* Object, const FTransactionObjectEvent&)
			{
				UMaterialEditorInstanceConstant* EdPtr = WeakEd.Get();
				if (EdPtr && EdPtr->SourceInstance && Object && Object->GetOuter() == EdPtr)
				{
					EdPtr->CopyToSourceInstance();
					EdPtr->SourceInstance->PostEditChange();
					FEditorSupportDelegates::RedrawAllViewports.Broadcast();
				}
			});

		return Ed;
	}
};

void CustomizeMaterialRow(
	IDetailPropertyRow& Row,
	TSharedRef<IPropertyHandle> Property,
	const FString& SlotKey,
	UMaterialInstanceConstant* MIC,
	bool bExpanded,
	TWeakPtr<IPropertyUtilities> WeakUtils)
{
	Property->SetOnPropertyValueChanged(FSimpleDelegate::CreateLambda([WeakUtils]
	{
		if (TSharedPtr<IPropertyUtilities> Utils = WeakUtils.Pin())
		{
			Utils->ForceRefresh();
		}
	}));

	if (!MIC)
	{
		return;
	}

	TSharedPtr<SWidget> NameWidget;
	TSharedPtr<SWidget> ValueWidget;
	Row.GetDefaultWidgets(NameWidget, ValueWidget, true);

	TWeakObjectPtr<UMaterialInstanceConstant> WeakMIC(MIC);
	Row.CustomWidget(false)
		.NameContent()
		[
			NameWidget.ToSharedRef()
		]
		.ValueContent()
		.HAlign(HAlign_Fill)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.FillWidth(1.f)
			.VAlign(VAlign_Center)
			[
				ValueWidget.ToSharedRef()
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(3.f, 0.f, 0.f, 0.f)
			[
				SNew(SButton)
				.ButtonStyle(FAppStyle::Get(), "SimpleButton")
				.ContentPadding(FMargin(4.f, 1.f))
				.OnClicked_Lambda([SlotKey, bExpanded, WeakUtils]() -> FReply
				{
					SetExpanded(SlotKey, !bExpanded);
					if (TSharedPtr<IPropertyUtilities> Utils = WeakUtils.Pin())
					{
						Utils->ForceRefresh();
					}
					return FReply::Handled();
				})
				[
					SNew(SHorizontalBox)
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					[
						SNew(SImage)
						.Image(FAppStyle::GetBrush(bExpanded ? "TreeArrow_Expanded" : "TreeArrow_Collapsed"))
					]
					+ SHorizontalBox::Slot()
					.AutoWidth()
					.VAlign(VAlign_Center)
					.Padding(2.f, 0.f, 0.f, 0.f)
					[
						SNew(STextBlock).Text(INVTEXT("MI"))
					]
				]
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(2.f, 0.f, 0.f, 0.f)
			[
				SNew(SButton)
				.ButtonStyle(FAppStyle::Get(), "SimpleButton")
				.ContentPadding(FMargin(4.f, 1.f))
				.Visibility_Lambda([bExpanded, WeakMIC]()
				{
					return (bExpanded && WeakMIC.IsValid() && WeakMIC->GetOutermost()->IsDirty())
						? EVisibility::Visible : EVisibility::Collapsed;
				})
				.OnClicked_Lambda([WeakMIC]() -> FReply
				{
					if (UMaterialInstanceConstant* Inst = WeakMIC.Get())
					{
						UEditorLoadingAndSavingUtils::SavePackages({ Inst->GetOutermost() }, true);
					}
					return FReply::Handled();
				})
				[
					SNew(STextBlock).Text(INVTEXT("Save*"))
				]
			]
		];
}

void AddNativeParameterRow(
	IDetailChildrenBuilder& ChildrenBuilder,
	UDEditorParameterValue* Parameter,
	UMaterialEditorInstanceConstant* EditorInstance,
	TWeakPtr<IPropertyUtilities> WeakUtils)
{
	FAddPropertyParams AddParams;
	AddParams.HideRootObjectNode(true);
	IDetailPropertyRow* PropertyRowPtr = ChildrenBuilder.AddExternalObjectProperty(
		{ Parameter }, TEXT("ParameterValue"), AddParams);
	if (!PropertyRowPtr)
	{
		return;
	}

	IDetailPropertyRow& PropertyRow = *PropertyRowPtr;
	TSharedPtr<IPropertyHandle> ValueHandle = PropertyRow.GetPropertyHandle();
	if (!ValueHandle.IsValid())
	{
		return;
	}

	if (UDEditorScalarParameterValue* ScalarParam = Cast<UDEditorScalarParameterValue>(Parameter))
	{
		if (ScalarParam->SliderMax > ScalarParam->SliderMin)
		{
			ValueHandle->SetInstanceMetaData(TEXT("UIMin"), FString::Printf(TEXT("%f"), ScalarParam->SliderMin));
			ValueHandle->SetInstanceMetaData(TEXT("UIMax"), FString::Printf(TEXT("%f"), ScalarParam->SliderMax));
		}
	}
	else if (UDEditorVectorParameterValue* VectorParam = Cast<UDEditorVectorParameterValue>(Parameter))
	{
		if (!VectorParam->ChannelNames.R.IsEmpty())
		{
			if (TSharedPtr<IPropertyHandle> H = ValueHandle->GetChildHandle(TEXT("R"))) H->SetPropertyDisplayName(VectorParam->ChannelNames.R);
		}
		if (!VectorParam->ChannelNames.G.IsEmpty())
		{
			if (TSharedPtr<IPropertyHandle> H = ValueHandle->GetChildHandle(TEXT("G"))) H->SetPropertyDisplayName(VectorParam->ChannelNames.G);
		}
		if (!VectorParam->ChannelNames.B.IsEmpty())
		{
			if (TSharedPtr<IPropertyHandle> H = ValueHandle->GetChildHandle(TEXT("B"))) H->SetPropertyDisplayName(VectorParam->ChannelNames.B);
		}
		if (!VectorParam->ChannelNames.A.IsEmpty())
		{
			if (TSharedPtr<IPropertyHandle> H = ValueHandle->GetChildHandle(TEXT("A"))) H->SetPropertyDisplayName(VectorParam->ChannelNames.A);
		}
	}

	TWeakObjectPtr<UDEditorParameterValue> WeakParam(Parameter);
	TWeakObjectPtr<UMaterialEditorInstanceConstant> WeakEd(EditorInstance);

	TAttribute<bool> IsOverridden = TAttribute<bool>::CreateLambda([WeakParam]()
	{
		return WeakParam.IsValid() && FMaterialPropertyHelpers::IsOverriddenExpression(WeakParam.Get());
	});

	FOnBooleanValueChanged OnOverrideChanged = FOnBooleanValueChanged::CreateLambda([WeakParam, WeakEd, WeakUtils](bool bNewValue)
	{
		UDEditorParameterValue* P = WeakParam.Get();
		UMaterialEditorInstanceConstant* Ed = WeakEd.Get();
		if (!P || !Ed)
		{
			return;
		}
		FMaterialPropertyHelpers::OnOverrideParameter(bNewValue, P, Ed);
		if (P->IsStaticParameter())
		{
			if (UMaterial* BaseMat = Ed->SourceInstance ? Ed->SourceInstance->GetMaterial() : nullptr)
			{
				IMaterialEditorModule::Get().GetVisibleMaterialParameters(BaseMat, Ed->SourceInstance, Ed->VisibleExpressions);
			}
			if (TSharedPtr<IPropertyUtilities> Utils = WeakUtils.Pin())
			{
				Utils->ForceRefresh();
			}
		}
	});

	FResetToDefaultOverride ResetOverride = FResetToDefaultOverride::Create(
		TAttribute<bool>::CreateLambda([WeakParam, WeakEd]()
		{
			return WeakParam.IsValid() && WeakEd.IsValid()
				&& FMaterialPropertyHelpers::ShouldShowResetToDefault(WeakParam.Get(), WeakEd.Get());
		}),
		FSimpleDelegate::CreateLambda([WeakParam, WeakEd]()
		{
			if (WeakParam.IsValid() && WeakEd.IsValid())
			{
				FMaterialPropertyHelpers::ResetToDefault(WeakParam.Get(), WeakEd.Get());
			}
		}));

	PropertyRow
		.DisplayName(FText::FromName(Parameter->ParameterInfo.Name))
		.ToolTip(FMaterialPropertyHelpers::GetParameterTooltip(Parameter, EditorInstance))
		.EditCondition(IsOverridden, OnOverrideChanged)
		.OverrideResetToDefault(ResetOverride);

	// Prevent SNiagaraStack from adding a second CDO-based reset arrow alongside our parent-relative reset arrow.
	ValueHandle->MarkResetToDefaultCustomized();

	TSharedPtr<SWidget> NameWidget;
	TSharedPtr<SWidget> ValueWidget;
	PropertyRow.GetDefaultWidgets(NameWidget, ValueWidget, true);

	if (UDEditorTextureParameterValue* TextureParam = Cast<UDEditorTextureParameterValue>(Parameter))
	{
		TWeakObjectPtr<UMaterialExpressionTextureSampleParameter> SamplerExpression;
		if (UMaterial* BaseMat = EditorInstance->SourceInstance ? EditorInstance->SourceInstance->GetMaterial() : nullptr)
		{
			SamplerExpression = BaseMat->FindExpressionByGUID<UMaterialExpressionTextureSampleParameter>(TextureParam->ExpressionId);
		}
		ValueWidget = SNew(SObjectPropertyEntryBox)
			.PropertyHandle(ValueHandle)
			.AllowedClass(UTexture::StaticClass())
			.ThumbnailPool(UThumbnailManager::Get().GetSharedThumbnailPool())
			.OnShouldFilterAsset_Lambda([SamplerExpression](const FAssetData& AssetData)
			{
				if (const UMaterialExpressionTextureSampleParameter* Expr = SamplerExpression.Get())
				{
					bool bVirtualTextured = false;
					AssetData.GetTagValue<bool>(TEXT("VirtualTextureStreaming"), bVirtualTextured);
					return bVirtualTextured != IsVirtualSamplerType(Expr->SamplerType);
				}
				return false;
			});
	}

	// SNiagaraStack overrides SetEnabled on the outer ValueWidget; wrapping keeps EditCondition dimming intact.
	ValueWidget->SetEnabled(IsOverridden);

	PropertyRow.CustomWidget(true)
		.NameContent()
		[
			NameWidget.ToSharedRef()
		]
		.ValueContent()
		.HAlign(HAlign_Fill)
		[
			SNew(SHorizontalBox)
			+ SHorizontalBox::Slot()
			.FillWidth(1.f)
			.VAlign(VAlign_Center)
			[
				ValueWidget.ToSharedRef()
			]
			+ SHorizontalBox::Slot()
			.AutoWidth()
			.VAlign(VAlign_Center)
			.Padding(3.f, 0.f, 0.f, 0.f)
			[
				SNew(SButton)
				.ButtonStyle(FAppStyle::Get(), "SimpleButton")
				.ContentPadding(0.f)
				.Visibility_Lambda([WeakParam, WeakEd]()
				{
					return (WeakParam.IsValid() && WeakEd.IsValid()
						&& FMaterialPropertyHelpers::ShouldShowResetToDefault(WeakParam.Get(), WeakEd.Get()))
						? EVisibility::Visible : EVisibility::Hidden;
				})
				.OnClicked_Lambda([WeakParam, WeakEd]() -> FReply
				{
					if (WeakParam.IsValid() && WeakEd.IsValid())
					{
						FMaterialPropertyHelpers::ResetToDefault(WeakParam.Get(), WeakEd.Get());
					}
					return FReply::Handled();
				})
				[
					SNew(SImage).Image(FAppStyle::GetBrush("PropertyWindow.DiffersFromDefault"))
				]
			]
		];
}

class FParameterGroupBuilder : public IDetailCustomNodeBuilder
{
public:
	FParameterGroupBuilder(
		FName InGroupId,
		FText InDisplayName,
		TArray<UDEditorParameterValue*> InParams,
		UMaterialEditorInstanceConstant* InEditorInstance,
		TWeakPtr<IPropertyUtilities> InWeakUtils)
		: GroupId(InGroupId)
		, DisplayName(MoveTemp(InDisplayName))
		, Params(MoveTemp(InParams))
		, EditorInstance(InEditorInstance)
		, WeakUtils(InWeakUtils)
	{
	}

	void GenerateHeaderRowContent(FDetailWidgetRow& NodeRow) override
	{
		NodeRow.NameContent()
		[
			SNew(STextBlock)
			.Font(IDetailLayoutBuilder::GetDetailFont())
			.Text(DisplayName)
		];
	}

	void GenerateChildContent(IDetailChildrenBuilder& ChildrenBuilder) override
	{
		UMaterialEditorInstanceConstant* Ed = EditorInstance.Get();
		if (!Ed)
		{
			return;
		}
		for (UDEditorParameterValue* Param : Params)
		{
			if (Param)
			{
				AddNativeParameterRow(ChildrenBuilder, Param, Ed, WeakUtils);
			}
		}
	}

	bool InitiallyCollapsed() const override { return false; }
	FName GetName() const override { return GroupId; }

private:
	FName GroupId;
	FText DisplayName;
	TArray<UDEditorParameterValue*> Params;
	TWeakObjectPtr<UMaterialEditorInstanceConstant> EditorInstance;
	TWeakPtr<IPropertyUtilities> WeakUtils;
};

template <typename TBuilderOwner>
void AddMaterialParameterGroups(
	TBuilderOwner& Owner,
	UMaterialEditorInstanceConstant* EditorInstance,
	const FString& GroupKeyPrefix,
	TWeakPtr<IPropertyUtilities> WeakUtils)
{
	for (FEditorParameterGroup& ParameterGroup : EditorInstance->ParameterGroups)
	{
		if (ParameterGroup.GroupAssociation != EMaterialParameterAssociation::GlobalParameter
			|| ParameterGroup.GroupName == FMaterialPropertyHelpers::LayerParamName)
		{
			continue;
		}

		TArray<UDEditorParameterValue*> VisibleParams;
		for (UDEditorParameterValue* Param : ParameterGroup.Parameters)
		{
			if (!Param || Cast<UDEditorMaterialLayersParameterValue>(Param) || UsesCustomPrimitiveData(EditorInstance->SourceInstance, Param))
			{
				continue;
			}
			if (EditorInstance->VisibleExpressions.Contains(Param->ParameterInfo))
			{
				VisibleParams.Add(Param);
			}
		}

		if (VisibleParams.IsEmpty())
		{
			continue;
		}

		const FName GroupId(*FString::Printf(TEXT("%s_%s"), *GroupKeyPrefix, *ParameterGroup.GroupName.ToString()));
		Owner.AddCustomBuilder(MakeShared<FParameterGroupBuilder>(
			GroupId, FText::FromName(ParameterGroup.GroupName), MoveTemp(VisibleParams), EditorInstance, WeakUtils));
	}
}

class FRendererDetails : public IDetailCustomization
{
	FEditorInstanceOwner EditorOwner;

	void CustomizeDetails(IDetailLayoutBuilder& Builder) override
	{
		EditorOwner.Reset();

		TArray<TWeakObjectPtr<UObject>> Objects;
		Builder.GetObjectsBeingCustomized(Objects);
		if (Objects.Num() != 1)
		{
			return;
		}

		const UNiagaraRendererProperties* Renderer = Cast<UNiagaraRendererProperties>(Objects[0].Get());
		if (!Renderer)
		{
			return;
		}

		const TSharedRef<IPropertyHandle> Property = Builder.GetProperty(TEXT("Material"));
		if (!Property->IsValidHandle())
		{
			return;
		}

		const FName CategoryName = FObjectEditorUtils::GetCategoryFName(Property->GetProperty());
		IDetailCategoryBuilder& Category = Builder.EditCategory(CategoryName);
		IDetailPropertyRow& MatRow = Category.AddProperty(Property);

		const FString SlotKey = MakeSlotKey(Renderer, 0);
		UMaterialInstanceConstant* MIC = GetMIC(Property);
		const bool bExpanded = MIC != nullptr && GetExpanded(SlotKey);
		const TWeakPtr<IPropertyUtilities> WeakUtils = Builder.GetPropertyUtilities();

		CustomizeMaterialRow(MatRow, Property, SlotKey, MIC, bExpanded, WeakUtils);

		if (bExpanded && MIC->GetMaterial())
		{
			UMaterialEditorInstanceConstant* Ed = EditorOwner.Init(MIC, WeakUtils);
			AddMaterialParameterGroups(Category, Ed, TEXT("NMI"), WeakUtils);
		}
	}
};

class FMeshOverrideDetails : public IPropertyTypeCustomization
{
	FEditorInstanceOwner EditorOwner;

	void CustomizeHeader(TSharedRef<IPropertyHandle> Struct, FDetailWidgetRow& Header,
		IPropertyTypeCustomizationUtils&) override
	{
		Header.NameContent()[Struct->CreatePropertyNameWidget()];
	}

	void CustomizeChildren(TSharedRef<IPropertyHandle> Struct, IDetailChildrenBuilder& Children,
		IPropertyTypeCustomizationUtils& Utils) override
	{
		EditorOwner.Reset();

		const TSharedRef<IPropertyHandle> Explicit = Struct->GetChildHandle(
			GET_MEMBER_NAME_CHECKED(FNiagaraMeshMaterialOverride, ExplicitMat)).ToSharedRef();
		IDetailPropertyRow& MatRow = Children.AddProperty(Explicit);

		TArray<UObject*> Objects;
		Struct->GetOuterObjects(Objects);
		if (Objects.Num() == 1)
		{
			if (const UNiagaraRendererProperties* Renderer = Cast<UNiagaraRendererProperties>(Objects[0]))
			{
				const int32 Index = Struct->GetIndexInArray();
				const FString SlotKey = MakeSlotKey(Renderer, Index);
				UMaterialInstanceConstant* MIC = GetMIC(Explicit);
				const bool bExpanded = MIC != nullptr && GetExpanded(SlotKey);
				const TWeakPtr<IPropertyUtilities> WeakUtils = Utils.GetPropertyUtilities();

				CustomizeMaterialRow(MatRow, Explicit, SlotKey, MIC, bExpanded, WeakUtils);

				if (bExpanded && MIC->GetMaterial())
				{
					UMaterialEditorInstanceConstant* Ed = EditorOwner.Init(MIC, WeakUtils);
					AddMaterialParameterGroups(Children, Ed, FString::Printf(TEXT("NMI_%d"), Index), WeakUtils);
				}
			}
		}

		Children.AddProperty(Struct->GetChildHandle(
			GET_MEMBER_NAME_CHECKED(FNiagaraMeshMaterialOverride, UserParamBinding)).ToSharedRef());
	}
};

void CollectMaterialPackage(
	const UMaterialInterface* Mat,
	const UPackage* SavedPackage,
	TArray<TWeakObjectPtr<UPackage>>& OutPackages)
{
	while (Mat && !Mat->IsAsset())
	{
		const UMaterialInstance* MI = Cast<UMaterialInstance>(Mat);
		if (!MI)
		{
			return;
		}
		Mat = MI->Parent;
	}
	if (!Mat)
	{
		return;
	}
	UPackage* MatPkg = Mat->GetOutermost();
	if (!MatPkg || MatPkg == SavedPackage || !MatPkg->IsDirty()
		|| MatPkg->HasAnyPackageFlags(PKG_PlayInEditor | PKG_CompiledIn))
	{
		return;
	}
	OutPackages.AddUnique(MatPkg);
}

void CollectRendererMaterials(
	const UNiagaraRendererProperties* Renderer,
	const UPackage* SavedPackage,
	TArray<TWeakObjectPtr<UPackage>>& OutPackages)
{
	if (!Renderer)
	{
		return;
	}

	TArray<UMaterialInterface*> UsedMaterials;
	Renderer->GetUsedMaterials(nullptr, UsedMaterials);
	for (const UMaterialInterface* Mat : UsedMaterials)
	{
		CollectMaterialPackage(Mat, SavedPackage, OutPackages);
	}

	if (const UNiagaraSpriteRendererProperties* Sprite = Cast<UNiagaraSpriteRendererProperties>(Renderer))
	{
		CollectMaterialPackage(Sprite->Material, SavedPackage, OutPackages);
	}
	else if (const UNiagaraRibbonRendererProperties* Ribbon = Cast<UNiagaraRibbonRendererProperties>(Renderer))
	{
		CollectMaterialPackage(Ribbon->Material, SavedPackage, OutPackages);
	}
	else if (const UNiagaraDecalRendererProperties* Decal = Cast<UNiagaraDecalRendererProperties>(Renderer))
	{
		CollectMaterialPackage(Decal->Material, SavedPackage, OutPackages);
	}
	else if (const UNiagaraMeshRendererProperties* Mesh = Cast<UNiagaraMeshRendererProperties>(Renderer))
	{
		for (const FNiagaraMeshMaterialOverride& Override : Mesh->OverrideMaterials)
		{
			CollectMaterialPackage(Override.ExplicitMat, SavedPackage, OutPackages);
		}
	}
}

void CollectNiagaraDirtyMaterialPackages(UPackage* SavedPackage, TArray<TWeakObjectPtr<UPackage>>& OutPackages)
{
	ForEachObjectWithPackage(SavedPackage, [SavedPackage, &OutPackages](UObject* Obj)
	{
		if (const UNiagaraSystem* System = Cast<UNiagaraSystem>(Obj))
		{
			for (const FNiagaraEmitterHandle& Handle : System->GetEmitterHandles())
			{
				if (const FVersionedNiagaraEmitterData* Data = Handle.GetEmitterData())
				{
					for (const UNiagaraRendererProperties* Renderer : Data->GetRenderers())
					{
						CollectRendererMaterials(Renderer, SavedPackage, OutPackages);
					}
				}
			}
			for (const UObject* ParamObj : System->GetExposedParameters().GetUObjects())
			{
				CollectMaterialPackage(Cast<UMaterialInterface>(ParamObj), SavedPackage, OutPackages);
			}
		}
		else if (const UNiagaraEmitter* Emitter = Cast<UNiagaraEmitter>(Obj))
		{
			Emitter->ForEachVersionData([SavedPackage, &OutPackages](const FVersionedNiagaraEmitterData& Data)
			{
				for (const UNiagaraRendererProperties* Renderer : Data.GetRenderers())
				{
					CollectRendererMaterials(Renderer, SavedPackage, OutPackages);
				}
			});
		}
		return true;
	}, false);
}

class FModule : public IModuleInterface
{
	TArray<FName> Renderers;
	FDelegateHandle PackageSavedHandle;
	FTSTicker::FDelegateHandle SaveTickerHandle;
	TArray<TWeakObjectPtr<UPackage>> PendingMaterialPackages;

	void OnPackageSaved(const FString&, UPackage* Package, FObjectPostSaveContext SaveContext)
	{
		if (!Package
			|| !GIsEditor
			|| IsRunningCommandlet()
			|| SaveContext.IsCooking()
			|| SaveContext.IsProceduralSave()
			|| (SaveContext.GetSaveFlags() & SAVE_FromAutosave) != 0)
		{
			return;
		}

		const int32 PrevCount = PendingMaterialPackages.Num();
		CollectNiagaraDirtyMaterialPackages(Package, PendingMaterialPackages);
		if (PendingMaterialPackages.Num() > PrevCount && !SaveTickerHandle.IsValid())
		{
			SaveTickerHandle = FTSTicker::GetCoreTicker().AddTicker(
				FTickerDelegate::CreateRaw(this, &FModule::FlushPendingMaterialSaves));
		}
	}

	bool FlushPendingMaterialSaves(float)
	{
		SaveTickerHandle.Reset();

		TArray<TWeakObjectPtr<UPackage>> Queued = MoveTemp(PendingMaterialPackages);
		PendingMaterialPackages.Reset();

		TArray<UPackage*> PackagesToSave;
		PackagesToSave.Reserve(Queued.Num());
		for (const TWeakObjectPtr<UPackage>& WeakPkg : Queued)
		{
			if (UPackage* Pkg = WeakPkg.Get())
			{
				if (Pkg->IsDirty())
				{
					PackagesToSave.AddUnique(Pkg);
				}
			}
		}

		if (PackagesToSave.Num() > 0)
		{
			UEditorLoadingAndSavingUtils::SavePackages(PackagesToSave, true);
		}
		return false;
	}

	void StartupModule() override
	{
		FPropertyEditorModule& Editor = FModuleManager::LoadModuleChecked<FPropertyEditorModule>("PropertyEditor");
		Renderers = {
			UNiagaraSpriteRendererProperties::StaticClass()->GetFName(),
			UNiagaraRibbonRendererProperties::StaticClass()->GetFName(),
			UNiagaraDecalRendererProperties::StaticClass()->GetFName()
		};
		for (FName Renderer : Renderers)
		{
			Editor.RegisterCustomClassLayout(Renderer,
				FOnGetDetailCustomizationInstance::CreateLambda([] { return MakeShared<FRendererDetails>(); }));
		}
		Editor.RegisterCustomPropertyTypeLayout(MeshOverrideType,
			FOnGetPropertyTypeCustomizationInstance::CreateLambda([] { return MakeShared<FMeshOverrideDetails>(); }));
		Editor.NotifyCustomizationModuleChanged();

		PackageSavedHandle = UPackage::PackageSavedWithContextEvent.AddRaw(this, &FModule::OnPackageSaved);
	}

	void ShutdownModule() override
	{
		if (PackageSavedHandle.IsValid())
		{
			UPackage::PackageSavedWithContextEvent.Remove(PackageSavedHandle);
			PackageSavedHandle.Reset();
		}
		if (SaveTickerHandle.IsValid())
		{
			FTSTicker::GetCoreTicker().RemoveTicker(SaveTickerHandle);
			SaveTickerHandle.Reset();
		}
		PendingMaterialPackages.Reset();

		if (FPropertyEditorModule* Editor = FModuleManager::GetModulePtr<FPropertyEditorModule>("PropertyEditor"))
		{
			for (FName Renderer : Renderers)
			{
				Editor->UnregisterCustomClassLayout(Renderer);
			}
			Editor->UnregisterCustomPropertyTypeLayout(MeshOverrideType);
			Editor->NotifyCustomizationModuleChanged();
		}
	}
};
}

IMPLEMENT_MODULE(NiagaraMaterialInspector::FModule, NiagaraMaterialInspector)
