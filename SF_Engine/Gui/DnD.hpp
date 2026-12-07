#pragma once
#include <Assets/AssetPipeline.hpp>
#include <Assets/AssetRef.hpp>
#include <Core/StlExtensions.hpp>
#include <LowLevel/Reflection/ReflectedTypes.hpp>
#include <Math/Vector.hpp>
#include <algorithm>
#include <string>
#include <type_traits>

#include "ImGui/ocornut/imgui.h"

namespace SF::Engine
{
    // ImGui drag-drop payload type for "an asset": the payload is the asset's 16-byte UUID. The asset browser
    // sets it on every asset tile; fields that take an asset accept it (and check the asset's class themselves).
    inline constexpr char kAssetDragPayload[] = "SF_ASSET";

    enum DnDResult
    {
        Continue,
        NewUUID,
    };

    template<typename T>
        requires std::is_base_of_v<AssetBase, T> && Reflection::HasRtti<T> && has_dnd_tag_v<T>
    DnDResult DnDField(const Vec2 size, UUID curr)
    {
        ImDrawList *dl = ImGui::GetWindowDrawList();
        Vec2 pos       = ImGui::GetItemRectMin();
        dl->AddRect(size, size, PackCol32(29, 29, 29, 1));
        dl->AddText(pos, PackCol32(1, 1, 1, 1), curr.ToString().c_str());

        const auto *ac = AssetController::Get();

        AssetBase *asset = ac->FindByUUID(curr).get();

        if (ImGui::BeginDragDropTarget())
        {
            if (const ImGuiPayload *payload = ImGui::AcceptDragDropPayload(T::RTTI_TypeName()))
            {
                UUID newData = UUID::FromBytes(static_cast<uint8_t *>(payload->Data));
                asset        = ac->FindByUUID(newData).get();
            }

            ImGui::EndDragDropTarget();
        }
        // DrawAssetCard(&asset);

        return Continue;
    }

    /**
     * @brief Inspector field for an AssetRef<T>: shows the referenced asset, accepts an asset of class T dragged
     *        from the asset browser, and has a clear button. Returns true when the reference changed.
     *
     * Drops of any other asset class are ignored (no drop highlight), which is how "this field takes a Material"
     * is enforced: the class is the type, so there is no type enum to compare.
     */
    template<typename T>
    bool DrawAssetRefField(AssetRef<T> &ref, const char *id = "##assetref")
    {
        bool changed = false;
        ImGui::PushID(id);

        const std::shared_ptr<T> asset = ref.Get();
        std::string label;
        if (asset)
            label = asset->name;
        else if (ref.IsNull())
            label = "None";
        else
            label = "Missing: " + ref.id.ToString();

        const float clearW = ref.IsNull() ? 0.0f : ImGui::GetFrameHeight() + ImGui::GetStyle().ItemSpacing.x;
        const float width  = std::max(1.0f, ImGui::GetContentRegionAvail().x - clearW);

        ImGui::Button(label.c_str(), Vec2(width, 0.0f));

        if (ImGui::IsItemHovered(ImGuiHoveredFlags_ForTooltip) && !ImGui::GetDragDropPayload())
        {
            if (asset)
                ImGui::SetTooltip("%s\n%s", asset->GetAssetClass().displayName.c_str(), ref.id.ToString().c_str());
            else if (!ref.IsNull())
                ImGui::SetTooltip("No asset with this id in the project:\n%s", ref.id.ToString().c_str());
            else
                ImGui::SetTooltip("Drop an asset here");
        }

        if (ImGui::BeginDragDropTarget())
        {
            // Peek first: only an asset of the right class gets the highlight and is delivered.
            if (const ImGuiPayload *peek =
                        ImGui::AcceptDragDropPayload(kAssetDragPayload, ImGuiDragDropFlags_AcceptPeekOnly);
                peek && peek->DataSize == static_cast<int>(sizeof(UUID)))
            {
                const UUID dropped = *static_cast<const UUID *>(peek->Data);
                const auto *assets = AssetController::Get();
                if (assets && assets->Find<T>(dropped))
                {
                    if (ImGui::AcceptDragDropPayload(kAssetDragPayload))
                    {
                        ref.Set(dropped);
                        changed = true;
                    }
                }
            }
            ImGui::EndDragDropTarget();
        }

        if (!ref.IsNull())
        {
            ImGui::SameLine();
            if (ImGui::Button("X", Vec2(ImGui::GetFrameHeight(), 0.0f)))
            {
                ref.Clear();
                changed = true;
            }
        }

        ImGui::PopID();
        return changed;
    }

    // Teaches the reflection inspector to draw AssetRef<T> fields with DrawAssetRefField. Registered per T,
    // because drawers are keyed by the field's C++ type. See AssetController::RegisterBuiltinFactories.
    template<typename T>
    bool RegisterAssetRefDrawer()
    {
        return FieldDrawers::Add<AssetRef<T>>([](WidgetBuilder &, AssetRef<T> &ref, const Reflection::FieldMeta &)
                                              { return DrawAssetRefField<T>(ref); });
    }
} // namespace SF::Engine
