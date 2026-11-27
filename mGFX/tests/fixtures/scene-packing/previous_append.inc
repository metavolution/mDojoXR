// Exact pre-optimization append body from IslandSceneStage, 2026-11-03.
    const auto append=[&](const std::vector<Selected>& selected,std::vector<Slot>& destination,bool mainView) {
        for (auto& slot:destination) {
            slot.first=static_cast<std::uint32_t>(instances_.size());
            for (const auto& s:selected) {
                const auto& p=*s.p;
                if (p.layer!=slot.layer || p.id%3!=slot.variant || (hasDetailVariants(p.layer) && s.detailed!=slot.detailed)) continue;
                mgfx::vk::InstanceData instance;
                instance.model=glm::translate(mgfx::math::mat4(1),vec3(p.x,p.y,p.z));
                instance.model=glm::rotate(instance.model,p.yaw,vec3(0,1,0));
                instance.model=glm::scale(instance.model,vec3(p.scale));
                if(isBankStyleGrass(p.layer))
                    instance.pbrOverride.w=-10000.f-p.windSpeedLimit;
                if (inspectionMode_==IslandInspectionMode::PlantId) {
                    auto h=p.id; h^=h>>30; h*=0xbf58476d1ce4e5b9ULL; h^=h>>27; h*=0x94d049bb133111ebULL; h^=h>>31;
                    instance.baseColorTint={.2f+.8f*float(h&255u)/255.f,.2f+.8f*float((h>>8)&255u)/255.f,
                        .2f+.8f*float((h>>16)&255u)/255.f,1.f};
                } else if (inspectionMode_==IslandInspectionMode::PlantLod) {
                    instance.baseColorTint=isGrass(p.layer) ? (s.detailed ? mgfx::math::vec4(1.f,.2f,.1f,1.f) :
                        mgfx::math::vec4(.1f,.85f,.2f,1.f)) : mgfx::math::vec4(.2f,.45f,1.f,1.f);
                }
                instances_.push_back(instance);
            }
            slot.count=static_cast<std::uint32_t>(instances_.size())-slot.first;
            metrics_.residentDrawRecordsByLayer[static_cast<unsigned>(slot.layer)-1]+=slot.count;
            if (mainView) {
                const auto triangles=geometry_.get(slot.layer,slot.variant,slot.detailed,slot.bark)->triangleCount()*slot.count;
                metrics_.triangles+=triangles;
                metrics_.trianglesByLayer[static_cast<unsigned>(slot.layer)-1]+=triangles;
            }
        }
    };
