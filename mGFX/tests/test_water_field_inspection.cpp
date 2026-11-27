#include "water/WaterFieldInspectionJson.h"
#include <iostream>
#include <limits>
#include <set>
#include <stdexcept>

namespace water=epi_sculpt::water;
namespace {
unsigned checks=0;
void require(bool condition,const char* message) {
    ++checks;
    if (!condition) throw std::runtime_error(message);
}
class Owner final : public water::WaterExternalResourceOwner {};
water::WaterPublication publication() {
    water::WaterPublication p;
    p.domain.widthMetres=p.domain.lengthMetres=2;
    p.domain.samplesX=p.domain.samplesZ=2;p.domain.generation=3;
    p.provenance.bodyId="lake";p.provenance.implementationId="test.inspection";
    p.provenance.configurationId="default";p.provenance.instanceId=4;
    p.provenance.resetEpoch=5;p.provenance.domainGeneration=3;
    p.provenance.publicationGeneration=6;p.provenance.acceptedSteps=7;
    p.provenance.acceptedTimeSeconds=.25;
    return p;
}
void shapeContracts() {
    const auto validate=[](water::FieldRole role,water::FieldSchema schema,
                           std::uint32_t width,std::uint32_t height,std::size_t bytes) {
        auto p=publication();
        p.fields.push_back({role,schema,width,height,std::make_shared<std::vector<std::uint8_t>>(bytes)});
        return water::validatePublication(p);
    };
    using R=water::FieldRole;
    using S=water::FieldSchema;
    require(validate(R::SurfaceDisplacement,S::RippleHeightF32V1,2,2,16).empty(),"metric ripple rejected");
    require(validate(R::SurfaceDisplacement,S::RippleHeightF32V1,3,2,24)=="water field role or dimensions do not match schema",
            "metric field escaped its domain extent");
    require(validate(R::SurfacePosition,S::RippleHeightF32V1,2,2,16)=="water field role or dimensions do not match schema",
            "wrong role accepted");
    require(validate(R::SurfaceDisplacement,S::RippleHeightF32V1,2,2,15)=="water host field has incorrect byte size",
            "wrong host payload size accepted");
    // Three stacked planes store one float per element, not a float3 per element.
    require(validate(R::SpectralSurface,S::GallerySpectralHeightF32x3V1,2,6,48).empty(),
            "stacked spectral planes used the wrong stride or domain restriction");
    require(validate(R::SpectralSurface,S::GallerySpectralHeightF32x3V1,2,6,144)=="water host field has incorrect byte size",
            "stacked spectral planes accepted a float3 stride");
    require(validate(R::Particles,S::ParticlePositionF32x4V1,3,2,96).empty(),"independent particle dimensions rejected");
    require(validate(R::Particles,S::ParticleStablePositionF32x4V1,3,1,48).empty(),"stable particle row rejected");
    require(validate(R::Particles,S::ParticleStablePositionF32x4V1,3,2,96)=="invalid stable particle position shape",
            "stable particle row rule or diagnostic changed");
    require(validate(R::ParticleIdentity,S::ParticleIdentityU32V1,3,1,12).empty(),"particle identity row rejected");
    require(validate(R::ParticleIdentity,S::ParticleIdentityU32V1,3,2,24)=="invalid particle identity shape",
            "particle identity row rule or diagnostic changed");
    for(auto schema:{S::GalleryClearwaterDescriptorV1,S::GalleryKoiDescriptorV1,S::GalleryParticleDescriptorV1}) {
        require(validate(R::Metadata,schema,1,1,64).empty(),"native descriptor rejected");
        require(validate(R::Metadata,schema,1,2,128)=="invalid Gallery descriptor shape",
                "descriptor height restriction changed");
        require(validate(R::Metadata,schema,2,1,128)=="invalid Gallery descriptor shape",
                "descriptor width restriction changed");
    }
    require(validate(R::WetMask,S::BodyMembershipU8V1,2,2,4).empty(),"body membership grid rejected");
    require(validate(R::Particles,S::ParticlePositionF32x4V1,
                     std::numeric_limits<std::uint32_t>::max(),std::numeric_limits<std::uint32_t>::max(),0)
                     =="water field role or dimensions do not match schema","field byte multiplication overflow accepted");
    require(validate(R::SurfaceDisplacement,static_cast<S>(999),2,2,16)=="unknown water field schema",
            "unknown schema validation changed");
}
void run() {
    std::set<std::string_view> roles,schemas;
    for(unsigned i=0;i<water::kWaterFieldRoleNames.size();++i) {
        const auto name=water::waterFieldRoleName(static_cast<water::FieldRole>(i));
        require(!name.empty() && name!="unknown" && roles.insert(name).second,"role names missing or ambiguous");
    }
    for(unsigned i=0;i<water::kWaterFieldSchemaNames.size();++i) {
        const auto name=water::waterFieldSchemaName(static_cast<water::FieldSchema>(i));
        require(!name.empty() && name!="unknown" && schemas.insert(name).second,"schema names missing or ambiguous");
    }
    require(water::waterFieldRoleName(water::FieldRole::SolverState)=="solver-state" &&
            water::waterFieldSchemaName(water::FieldSchema::CoastalHydroStateF32x4V1)=="coastal-hydro-state-f32x4-v1",
            "scientific state labels are wrong");
    require(water::waterFieldSchemaName(water::FieldSchema::ParticleStablePositionF32x4V1)=="particle-stable-position-f32x4-v1" &&
            water::waterFieldRoleName(static_cast<water::FieldRole>(-1))=="unknown" &&
            water::waterFieldSchemaName(static_cast<water::FieldSchema>(999))=="unknown","unknown ID fallback failed");

    auto host=publication();
    // Contents need not be numerically meaningful: this inspector never decodes them.
    auto bytes=std::make_shared<std::vector<std::uint8_t>>(16,255);
    host.fields.push_back({water::FieldRole::SurfaceDisplacement,water::FieldSchema::RippleHeightF32V1,2,2,bytes});
    const auto owners=bytes.use_count();
    const auto summary=water::inspectWaterFieldStorage(host);
    require(summary && summary->hostFields==1 && summary->externalFields==0 && summary->hostPayloadBytes==16 &&
            summary->externalRegionBytes==0 && summary->externalAllocationBytes==0 && !summary->externalLease,
            "host payload summary is wrong");
    require(bytes.use_count()==owners,"summary retained host storage");
    const auto metadata=water::waterFieldMetadataJson(host.fields[0]);
    require(metadata.at("roleId")==1 && metadata.at("schemaId")==6 && metadata.at("width")==2 && metadata.at("height")==2,
            "legacy numeric metadata changed");
    require(metadata.at("roleName")=="surface-displacement" && metadata.at("schemaName")=="ripple-height-f32-v1" &&
            metadata.at("transport")=="host" && metadata.at("payloadBytes")==16 && !metadata.contains("byteOffset"),
            "host metadata did not explain its recorded IDs");
    auto encoded=water::waterFieldStorageJson(host);
    require(encoded.at("transport")=="host" && encoded.at("externalLease").is_null() &&
            encoded.at("schema")=="epic.water.field-storage.v1","host JSON contract is wrong");
    require(nlohmann::json::parse(encoded.dump())==encoded,"storage JSON is not round-trippable");
    host.fields.push_back(host.fields.front());
    require(water::inspectWaterFieldStorage(host)->hostPayloadBytes==32,"logical host views were incorrectly deduplicated");

    auto external=publication();
    external.provenance.transportGeneration=std::numeric_limits<std::uint64_t>::max();
    const epi_sculpt::ExperimentExternalLease lease{2,external.provenance.transportGeneration,
        std::numeric_limits<std::uint64_t>::max()};
    auto owner=std::make_shared<Owner>();
    std::weak_ptr<Owner> lifetime=owner;
    external.fields.push_back({water::FieldRole::SurfaceDisplacement,water::FieldSchema::RippleHeightF32V1,2,2,
        {},water::WaterExternalField{lease,{0,16},64,owner}});
    external.fields.push_back({water::FieldRole::Bed,water::FieldSchema::TankBedHeightF32V1,2,2,
        {},water::WaterExternalField{lease,{16,16},64,owner}});
    const auto ownerCount=owner.use_count();
    const auto externalSummary=water::inspectWaterFieldStorage(external);
    require(externalSummary && externalSummary->externalFields==2 && externalSummary->hostFields==0 &&
            externalSummary->externalRegionBytes==32 && externalSummary->externalAllocationBytes==64,
            "external allocation was counted per field or padding lost");
    require(owner.use_count()==ownerCount,"inspection retained a native owner");
    encoded=water::waterFieldStorageJson(external);
    require(encoded.at("transport")=="external" && encoded["externalLease"]["slotIndex"]==2 &&
            encoded["externalLease"]["allocationGeneration"]=="18446744073709551615" &&
            encoded["externalLease"]["readySerial"]=="18446744073709551615",
            "external identities were truncated or encoded as unsafe floating-point counters");
    require(nlohmann::json::parse(encoded.dump())==encoded,"full-width external metadata did not round-trip");
    require(water::waterFieldMetadataJson(external.fields[1]).at("byteOffset")==16 &&
            water::waterFieldMetadataJson(external.fields[1]).at("payloadBytes")==16,"external region explanation is wrong");
    // Overlap is a logical-view property, not another physical allocation.
    external.fields[1].external->region.byteOffset=0;
    require(water::inspectWaterFieldStorage(external)->externalRegionBytes==32 &&
            water::inspectWaterFieldStorage(external)->externalAllocationBytes==64,"overlapping views confused storage accounting");
    external.fields.push_back({water::FieldRole::BarrierMask,water::FieldSchema::TankBarrierMaskU8V1,2,2,
        std::make_shared<std::vector<std::uint8_t>>(4,0)});
    const auto hybrid=water::waterFieldStorageJson(external);
    require(hybrid.at("transport")=="hybrid" && hybrid.at("hostFields")==1 && hybrid.at("externalFields")==2 &&
            hybrid.at("hostPayloadBytes")==4 && hybrid.at("externalRegionBytes")==32 && hybrid.at("externalAllocationBytes")==64,
            "hybrid auxiliary fields were not described separately");
    require(external.provenance.acceptedSteps==7 && external.provenance.acceptedTimeSeconds==.25 &&
            external.provenance.publicationGeneration==6,"inspection changed scientific provenance");

    auto invalid=external;
    invalid.fields[1].external->lease.readySerial=1;
    require(!water::inspectWaterFieldStorage(invalid) && water::waterFieldStorageJson(invalid).is_null(),
            "mixed external generations produced a plausible summary");
    invalid=external;invalid.fields[0].external->region.byteSize=15;
    require(water::waterFieldStorageJson(invalid).is_null(),"bad external region produced a summary");
    invalid=external;invalid.fields[0].bytes=bytes;
    require(water::waterFieldStorageJson(invalid).is_null() &&
            water::waterFieldMetadataJson(invalid.fields[0]).at("transport")=="unknown" &&
            water::waterFieldMetadataJson(invalid.fields[0]).at("payloadBytes").is_null(),
            "ambiguous field resources were presented as a known transport");
    invalid=publication();
    require(water::waterFieldStorageJson(invalid).is_null(),"empty publication appeared consumable");
    auto unknown=host.fields[0];unknown.schema=static_cast<water::FieldSchema>(999);
    const auto unknownJson=water::waterFieldMetadataJson(unknown);
    require(unknownJson.at("schemaId")==999 && unknownJson.at("schemaName")=="unknown",
            "unknown recorded ID was lost or given a known meaning");
    external.fields.clear();owner.reset();
    require(lifetime.expired(),"retained summaries/JSON kept native resource owners alive");
    require(summary->hostPayloadBytes==16 && externalSummary->externalAllocationBytes==64,
            "inspection snapshots depended on later source mutation");
}
}
int main() {
    try {run();shapeContracts();}
    catch(const std::exception& error) {std::cerr<<"Water field inspection failed: "<<error.what()<<'\n';return 1;}
    std::cout<<"Water field inspection: "<<checks<<" checks passed\n";
}
