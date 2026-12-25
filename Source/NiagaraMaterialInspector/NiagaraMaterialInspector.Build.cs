using UnrealBuildTool;

public class NiagaraMaterialInspector : ModuleRules
{
    public NiagaraMaterialInspector(ReadOnlyTargetRules Target) : base(Target)
    {
        PCHUsage = PCHUsageMode.UseExplicitOrSharedPCHs;
        PrivateDependencyModuleNames.AddRange(new[]
        {
            "Core", "CoreUObject", "Engine", "Slate", "SlateCore", "InputCore",
            "AppFramework", "UnrealEd", "PropertyEditor", "MaterialEditor", "RenderCore",
            "Niagara", "NiagaraCore"
        });
    }
}
