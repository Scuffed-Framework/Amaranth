#include "Entity.hpp"
#include <Math/Transform.hpp>
#include <cassert>
#include <utility>

namespace Amaranth
{
    Entity::Entity(std::string entityName) : name(std::move(entityName)) { AddComponent<Transform>(); }

    // NOTE: moving a *registered* entity is not supported: the registry's lookup and
    // name index point at `other`'s address. The moved-to entity starts out unregistered
    // (ownerRegistry stays null). Registered entities should live in unique_ptrs and be
    // reparented via EntityRegistry::Reparent instead.
    Entity::Entity(Entity &&other) noexcept :
        components(std::move(other.components)), children(std::move(other.children)), tags(std::move(other.tags)),
        name(std::move(other.name)), id(other.id), parent(other.parent), markedForRemoval(other.markedForRemoval),
        active(other.active)
    {
        // Update parent pointers in moved children
        for (const auto &child: children)
        {
            child->parent = this;
        }

        // Update owner pointers in moved components
        for (const auto &component: components | std::views::values)
        {
            component->SetOwner(this);
        }

        // Reset the moved-from object
        other.parent           = nullptr;
        other.id               = 0;
        other.active           = false;
        other.markedForRemoval = false;
        other.ownerRegistry    = nullptr;
    }

    Entity &Entity::operator=(Entity &&other) noexcept
    {
        if (this != &other)
        {
            ShutdownComponents(); // components about to be overwritten
            name             = std::move(other.name);
            tags             = std::move(other.tags);
            active           = other.active;
            components       = std::move(other.components);
            parent           = other.parent;
            children         = std::move(other.children);
            id               = other.id;
            markedForRemoval = other.markedForRemoval;
            ownerRegistry    = nullptr; // see note on the move constructor

            // Update parent pointers in moved children
            for (auto &child: children)
            {
                child->parent = this;
            }

            // Update owner pointers in moved components
            for (auto &component: components | std::views::values)
            {
                component->SetOwner(this);
            }

            // Reset the moved-from object
            other.parent           = nullptr;
            other.id               = 0;
            other.active           = false;
            other.markedForRemoval = false;
            other.ownerRegistry    = nullptr;
        }
        return *this;
    }

    void Entity::AddTag(const std::string &tag)
    {
        if (std::ranges::find(tags, tag) == tags.end()) // not found
            tags.emplace_back(tag);
        else
            Log::Warning("Call to add tag to entity failed because the entity already has that tag."); // wont crash the
        // engine so warn.
    }

    void Entity::RemoveTag(const std::string &tag)
    {
        if (std::ranges::find(tags, tag) != tags.end()) // found
            std::erase(tags, tag);
        else
            Log::Warning("Entity does not have the tag:{}", tag);
    }

    void Entity::SetName(const std::string &newName)
    {
        if (ownerRegistry)
            ownerRegistry->RenameEntity(this, newName); // updates `name` and the index together
        else
            name = newName;
    }

    Entity *Entity::AdoptChild(std::unique_ptr<Entity> child)
    {
        if (!child)
            return nullptr;
        assert(child->parent == nullptr && "Entity already has a parent; use SetParent() to reparent");

        child->parent = this;
        Entity *ptr   = child.get();
        children.push_back(std::move(child));
        return ptr;
    }

    std::unique_ptr<Entity> Entity::ReleaseChild(Entity *child)
    {
        auto it =
                std::ranges::find_if(children, [child](const std::unique_ptr<Entity> &c) { return c.get() == child; });

        if (it == children.end())
            return nullptr;

        std::unique_ptr<Entity> released = std::move(*it);
        children.erase(it);
        released->parent = nullptr;
        return released;
    }

    bool Entity::DestroyChild(Entity *child)
    {
        auto it =
                std::ranges::find_if(children, [child](const std::unique_ptr<Entity> &c) { return c.get() == child; });

        if (it == children.end())
            return false;

        children.erase(it); // unique_ptr dtor cascades through descendants
        return true;
    }

    bool Entity::IsSelfOrDescendant(const Entity *candidate) const
    {
        if (candidate == this)
            return true;
        for (auto &child: children)
        {
            if (child->IsSelfOrDescendant(candidate))
                return true;
        }
        return false;
    }

    bool Entity::SetParent(Entity *newParent)
    {
        if (newParent == parent)
            return true;

        // Cycle iff newParent is this entity or lives inside its subtree.
        if (newParent && IsSelfOrDescendant(newParent))
        {
            Log::Warning("SetParent refused: '{}' can't be moved under itself or one of its descendants.", name);
            return false;
        }

        // Registered: the registry knows how to handle roots, null parents and its index.
        if (ownerRegistry)
            return ownerRegistry->Reparent(this, newParent);

        // Unregistered: we can only move between parents, since a bare Entity can't own itself.
        if (!parent || !newParent)
        {
            Log::Warning("SetParent refused on '{}': unregistered entities need both a current and a new parent. "
                         "Use EntityRegistry::Reparent for roots.",
                         name);
            return false;
        }

        std::unique_ptr<Entity> self = parent->ReleaseChild(this);
        if (!self)
            return false;

        newParent->AdoptChild(std::move(self));
        return true;
    }

    std::unique_ptr<Entity> Entity::Clone() const
    {
        auto copy    = CreateInstance();
        copy->name   = name;
        copy->tags   = tags;
        copy->active = active;
        // markedForRemoval intentionally not copied

        for (const auto &[ti, comp]: components)
        {
            auto c = comp->Clone();
            if (!c)
            {
                Log::Warning("Component '{}' is not cloneable, skipped.", comp->GetTypeName());
                continue;
            }
            c->SetOwner(copy.get());
            copy->components[ti] = std::move(c); // replaces the default Transform, if the ctor adds one
        }

        for (const auto &child: children)
            copy->AdoptChild(child->Clone()); // sets child->parent = copy

        return copy;
    }

    bool Entity::RemoveComponentByType(std::type_index ti)
    {
        if (ti == std::type_index(typeid(Transform)))
        {
            Log::Warning("Refusing to remove Transform, every entity must have one.");
            return false;
        }

        auto it = components.find(ti);
        if (it == components.end())
            return false;

        RetireComponent(std::move(it->second));
        components.erase(it);
        return true;
    }

    Component *Entity::FindComponentByTypeName(std::string_view typeName)
    {
        for (const auto &c: components | std::views::values)
            if (c && c->GetTypeName() == typeName)
                return c.get();
        return nullptr;
    }

    bool Entity::IsActiveInHierarchy() const
    {
        for (auto e = this; e; e = e->parent)
            if (!e->active)
                return false;
        return true;
    }

    // Callbacks may add/remove components (rehashing `components`), so never iterate the map while calling out.
    std::vector<Component *> Entity::SnapshotComponents() const
    {
        std::vector<Component *> out;
        out.reserve(components.size());
        for (const auto &component: components | std::views::values)
            out.push_back(component.get());
        return out;
    }

    void Entity::Serialize(XMLNode &node) const
    {
        node.SetAttribute("name", GetName());
        node.SetAttribute("active", IsActive());

        if (!tags.empty())
        {
            XMLNode tagsTemp = node.AddChild("Tags");
            for (const auto &tag: tags)
            {
                XMLNode t = tagsTemp.AddChild("Tag");
                t.SetAttribute("value", tag);
            }
        }

        // components is an unordered_map; sort by type name so saves are stable / diffable.
        std::vector<const Component *> comps;
        comps.reserve(components.size());
        for (const auto &c: components | std::views::values)
            if (c && !c->IsRemoved())
                comps.push_back(c.get());
        std::ranges::sort(comps,
                          [](const Component *a, const Component *b) { return a->GetTypeName() < b->GetTypeName(); });

        for (const Component *c: comps)
        {
            XMLNode cn = node.AddChild("Component");
            cn.SetAttribute("CType", std::string(c->GetTypeName()));
            c->Serialize(cn);
        }
    }

    void Entity::Deserialize(const XMLNode &node)
    {
        bool activeTemp = true;
        node.GetAttribute("active", activeTemp);
        SetActive(activeTemp);

        if (XMLNode tagsTemp = node.GetChild("Tags"); tagsTemp.IsValid())
        {
            for (XMLNode t: tagsTemp.GetChildren("Tag"))
            {
                std::string value;
                t.GetAttribute("value", value);
                if (!value.empty())
                    tags.push_back(std::move(value));
            }
        }

        for (XMLNode cn: node.GetChildren("Component"))
        {
            std::string type;
            cn.GetAttribute("CType", type);
            if (type.empty())
                continue;

            // Transform already exists on every entity; anything else is created from the factory.
            Component *comp = FindComponentByTypeName(type);
            if (!comp)
            {
                if (!Component::IsRegistered(type))
                {
                    Log::Warning("Scene: entity '{}' has unknown component '{}', skipped.", GetName(), type);
                    continue;
                }
                comp = AddComponent(Component::Create(type));
                if (!comp)
                    continue;
            }
            comp->Deserialize(cn);
        }
    }
    EntityRegistry::EntityRegistry(EntityRegistry &&other) noexcept :
        roots(std::move(other.roots)), lookup(std::move(other.lookup)), nameIndex(std::move(other.nameIndex)),
        nextId(other.nextId)
    {
        other.Clear();
        Rebind();
    }

    EntityRegistry &EntityRegistry::operator=(EntityRegistry &&other) noexcept
    {
        if (this != &other)
        {
            roots     = std::move(other.roots);
            lookup    = std::move(other.lookup);
            nameIndex = std::move(other.nameIndex);
            nextId    = other.nextId;
            other.Clear();
            Rebind();
        }
        return *this;
    }

    void EntityRegistry::Clear()
    {
        ++tickDepth_; // a Shutdown() callback that destroys entities is deferred, not re-entered
        ForEach([](Entity *e) { e->ShutdownComponents(); }); // while the whole tree is still alive
        --tickDepth_;
        roots.clear();
        lookup.clear();
        nameIndex.clear();
        nextId = 2;
    }

    Entity *EntityRegistry::CreateEntity(const std::string &name, Entity *parent)
    {
        if (!parent)
            return CreateEntity(name);

        Entity *ptr = parent->AddChild(name);
        RegisterEntity(ptr);
        return ptr;
    }

    void EntityRegistry::DestroyEntity(Entity *entity)
    {
        if (!IsValid(entity))
            return;

        // Mid-Tick a callback may be running on this very entity: defer to CleanupRemovedEntities().
        if (tickDepth_ > 0)
        {
            entity->MarkForRemoval();
            return;
        }

        ++tickDepth_; // a Shutdown() callback that destroys entities is deferred, not re-entered
        VisitRecursive(entity, [](Entity *e) { e->ShutdownComponents(); });
        --tickDepth_;

        // Unregister first: this also clears ids/back-pointers while the
        // whole subtree is still alive.
        UnregisterSubtree(entity);

        if (Entity *parent = entity->GetParent())
        {
            parent->DestroyChild(entity);
        } else
        {
            auto it = std::ranges::find_if(roots,
                                           [entity](const std::unique_ptr<Entity> &e) { return e.get() == entity; });
            if (it != roots.end())
                roots.erase(it);
        }
    }

    Entity *EntityRegistry::Find(EntityId id) const
    {
        auto it = lookup.find(id);
        return it != lookup.end() ? it->second : nullptr;
    }

    /**
     * @brief Returns one entity with this name, or nullptr. With duplicate
     *        names, which one you get is unspecified; use FindAllByName.
     */
    Entity *EntityRegistry::FindByName(const std::string &name) const
    {
        auto it = nameIndex.find(name);
        return it != nameIndex.end() ? it->second : nullptr;
    }

    std::vector<Entity *> EntityRegistry::FindAllByName(const std::string &name) const
    {
        std::vector<Entity *> out;
        auto [first, last] = nameIndex.equal_range(name);
        for (auto it = first; it != last; ++it)
            out.push_back(it->second);
        return out;
    }

    bool EntityRegistry::Reparent(Entity *entity, Entity *newParent)
    {
        if (!IsValid(entity) || (newParent && !IsValid(newParent)))
            return false;

        if (entity->GetParent() == newParent)
            return true; // already there (also covers root -> root)

        // Cycle iff newParent is the entity itself or lives inside its subtree.
        if (newParent && entity->IsSelfOrDescendant(newParent))
        {
            Log::Warning("Reparent refused: '{}' can't be moved under itself or one of its descendants.",
                         entity->GetName());
            return false;
        }

        std::unique_ptr<Entity> owned;

        if (Entity *oldParent = entity->GetParent())
        {
            owned = oldParent->ReleaseChild(entity);
        } else
        {
            auto it = std::ranges::find_if(roots,
                                           [entity](const std::unique_ptr<Entity> &e) { return e.get() == entity; });
            if (it != roots.end())
            {
                owned = std::move(*it);
                roots.erase(it);
            }
        }

        if (!owned)
        {
            Log::Warning("Reparent failed: '{}' isn't owned where the registry expected.", entity->GetName());
            return false;
        }

        if (newParent)
            newParent->AdoptChild(std::move(owned));
        else
            roots.push_back(std::move(owned)); // ReleaseChild already nulled the parent pointer

        return true;
    }
    void EntityRegistry::Tick()
    {
        std::vector<EntityId> ids;
        ForEach([&](Entity *e) { ids.push_back(e->GetId()); });

        {
            struct Scope
            {
                int &depth;
                explicit Scope(int &d) : depth(d) { ++depth; }
                ~Scope() { --depth; }
            } scope{tickDepth_};

            // Ids, not pointers, and re-looked-up each time: callbacks may destroy entities.
            for (const EntityId id: ids)
                if (Entity *e = Find(id); e && !e->IsMarkedForRemoval())
                    e->SyncComponents();

            for (const EntityId id: ids)
                if (Entity *e = Find(id); e && !e->IsMarkedForRemoval() && e->IsActiveInHierarchy())
                    e->UpdateComponents();
        }

        ForEach([](Entity *e) { e->FlushGraveyard(); });
    }
    void EntityRegistry::CleanupRemovedEntities()
    {
        // Collect IDs, not pointers: destroying a marked parent also destroys
        // marked descendants, and a raw pointer to one of those would dangle.
        std::vector<EntityId> toRemove;
        ForEach(
                [&](Entity *e)
                {
                    if (e->IsMarkedForRemoval())
                        toRemove.push_back(e->GetId());
                });

        for (EntityId id: toRemove)
        {
            if (Entity *e = Find(id)) // null if already destroyed with an ancestor
                DestroyEntity(e);
        }
    }

    void EntityRegistry::RenameEntity(Entity *entity, const std::string &newName)
    {
        if (!entity)
            return;

        if (!IsValid(entity)) // not ours: nothing to index
        {
            entity->name = newName;
            return;
        }

        if (entity->name == newName)
            return;

        RemoveFromNameIndex(entity);
        entity->name = newName;
        nameIndex.emplace(newName, entity);
    }

    std::unique_ptr<Entity> EntityRegistry::RemoveRoot(Entity *entity)
    {
        auto it = std::ranges::find_if(roots,
                                       [entity](const std::unique_ptr<Entity> &root) { return root.get() == entity; });

        if (it == roots.end())
            return nullptr;

        auto owned = std::move(*it);
        roots.erase(it);

        UnregisterSubtree(owned.get());
        owned->SetParentRaw(nullptr);

        return owned;
    }

    Entity *EntityRegistry::AdoptRoot(std::unique_ptr<Entity> entity)
    {
        if (!entity)
            return nullptr;
        assert(entity->GetParent() == nullptr && "AdoptRoot needs an unparented entity");

        Entity *ptr = entity.get();
        RegisterSubtree(ptr);
        roots.push_back(std::move(entity));
        return ptr;
    }

    Entity *EntityRegistry::DuplicateEntity(Entity *source)
    {
        if (!source)
            return nullptr;

        auto copy = source->Clone();
        copy->SetName(source->GetName() + " (Copy)"); // only the top-level copy is renamed

        Entity *ptr = copy.get();
        RegisterSubtree(ptr);

        if (Entity *parent = source->GetParent())
            parent->AdoptChild(std::move(copy));
        else
            roots.push_back(std::move(copy));

        return ptr;
    }
    void EntityRegistry::VisitRecursive(Entity *entity, const std::function<void(Entity *)> &fn) const
    {
        fn(entity);
        for (auto &child: entity->GetChildren())
            VisitRecursive(child.get(), fn);
    }

    // The single place an entity enters lookup + name index.
    void EntityRegistry::RegisterEntity(Entity *entity)
    {
        const EntityId id = nextId++;
        entity->SetId(id);
        entity->ownerRegistry = this;
        lookup[id]            = entity;
        nameIndex.emplace(entity->GetName(), entity);
    }

    void EntityRegistry::RegisterSubtree(Entity *entity)
    {
        RegisterEntity(entity);
        for (auto &child: entity->GetChildren())
            RegisterSubtree(child.get());
    }

    // The single place an entity leaves lookup + name index.
    void EntityRegistry::UnregisterSubtree(Entity *entity)
    {
        RemoveFromNameIndex(entity);
        lookup.erase(entity->GetId());
        entity->SetId(InvalidEntityId);
        entity->ownerRegistry = nullptr;
        for (auto &child: entity->GetChildren())
            UnregisterSubtree(child.get());
    }

    void EntityRegistry::RemoveFromNameIndex(Entity *entity)
    {
        auto range = nameIndex.equal_range(entity->GetName());
        for (auto it = range.first; it != range.second; ++it)
        {
            if (it->second == entity)
            {
                nameIndex.erase(it);
                return;
            }
        }

        // Fallback: `name` is a public member, so someone may have renamed the
        // entity without going through SetName. Find it by pointer instead.
        for (auto it = nameIndex.begin(); it != nameIndex.end(); ++it)
        {
            if (it->second == entity)
            {
                nameIndex.erase(it);
                return;
            }
        }
    }

    // Re-point every entity's back-pointer at this registry (after a move).
    void EntityRegistry::Rebind()
    {
        ForEach([this](Entity *e) { e->ownerRegistry = this; });
    }

    void Entity::SyncComponents() const
    {
        const bool ownerActive = IsActiveInHierarchy();
        for (Component *c: SnapshotComponents())
            if (!c->IsRemoved())
                c->SyncLifecycle(ownerActive);
    }

    void Entity::UpdateComponents() const
    {
        for (Component *c: SnapshotComponents())
            if (c->IsLive()) // false once an earlier callback removed or disabled it
                c->Update();
    }

    void Entity::ShutdownComponents() const
    {
        for (Component *c: SnapshotComponents())
            c->ShutdownLifecycle();
    }

    void Entity::RetireComponent(std::unique_ptr<Component> component)
    {
        if (!component)
            return;

        component->ShutdownLifecycle();
        component->SetRemoved(true);

        if (ownerRegistry && ownerRegistry->IsTicking())
            graveyard_.push_back(std::move(component)); // a callback up the stack may still point at it
    }
} // namespace Amaranth
