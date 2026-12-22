r"""One-shot UE Editor Python script to:
1. Import ViewThumbs (7 PNGs) into /Game/TestPlatform/UI/Holo/ViewThumbs
2. Import RuntimePlates (6 PNGs) into /Game/TestPlatform/UI/Holo/RuntimePlates
3. Rebuild and save /Game/TestPlatform/UI/Holo/WBP_CarlaRuntimeHud from C++
   URuntimeHudWidget::PopulateDefaultWidgetTree().
"""

import glob
import os
import unreal

PROJECT_DIR = unreal.Paths.project_dir()


def import_folder(sub_folder: str, pattern: str) -> int:
    src_dir = os.path.normpath(
        os.path.join(PROJECT_DIR, "Content", "TestPlatform", "UI", "Holo", sub_folder)
    )
    dest_path = f"/Game/TestPlatform/UI/Holo/{sub_folder}"
    pngs = sorted(glob.glob(os.path.join(src_dir, pattern)))
    if not pngs:
        unreal.log_warning(f"[sync_runtime_hud] No {pattern} found in {src_dir}")
        return 0

    tasks = []
    for png in pngs:
        task = unreal.AssetImportTask()
        task.filename = png
        task.destination_path = dest_path
        task.destination_name = os.path.splitext(os.path.basename(png))[0]
        task.replace_existing = True
        task.automated = True
        task.save = True
        tasks.append(task)

    unreal.AssetToolsHelpers.get_asset_tools().import_asset_tasks(tasks)

    imported = 0
    for task in tasks:
        for obj_path in task.imported_object_paths:
            tex = unreal.EditorAssetLibrary.load_asset(obj_path)
            if isinstance(tex, unreal.Texture2D):
                tex.set_editor_property("srgb", True)
                tex.set_editor_property("lod_group", unreal.TextureGroup.TEXTUREGROUP_UI)
                tex.set_editor_property(
                    "compression_settings",
                    unreal.TextureCompressionSettings.TC_EDITOR_ICON,
                )
                tex.set_editor_property("mip_gen_settings", unreal.TextureMipGenSettings.TMGS_NO_MIPMAPS)
                tex.set_editor_property("never_stream", True)
                tex.set_editor_property("filter", unreal.TextureFilter.TF_BILINEAR)
                unreal.EditorAssetLibrary.save_loaded_asset(tex, only_if_is_dirty=False)
                imported += 1
    unreal.log(f"[sync_runtime_hud] Imported & saved {imported} textures into {dest_path}")
    return imported


def rebuild_runtime_hud() -> bool:
    asset_path = "/Game/TestPlatform/UI/Holo/WBP_CarlaRuntimeHud"
    if unreal.EditorAssetLibrary.does_asset_exist(asset_path):
        unreal.log(f"[sync_runtime_hud] Removing stale {asset_path} before clean rebuild...")
        unreal.EditorAssetLibrary.delete_asset(asset_path)
    ok = unreal.TestPlatformWidgetBuilder.build_runtime_hud_widget("/Game/TestPlatform/UI/Holo")
    if ok:
        unreal.log("[sync_runtime_hud] WBP_CarlaRuntimeHud rebuilt and saved successfully.")
    else:
        unreal.log_error("[sync_runtime_hud] Failed to rebuild WBP_CarlaRuntimeHud.")
    return bool(ok)


import_folder("ViewThumbs", "T_ViewThumb_*.png")
import_folder("RuntimePlates", "T_Runtime*.png")
rebuild_runtime_hud()
