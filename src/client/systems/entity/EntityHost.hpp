#pragma once
#include "client/systems/entity/EntityQuery.hpp"

namespace perlin::entity {
    struct EntityHost final : molang::Host, QueryContext {
        bool Query(const std::string& name, const molang::Args& args, molang::Value& out) override;
        bool QueryFast(molang::QueryCode code, const std::string& name, const molang::Args& args,
                       molang::Value& out) override;

        bool Volatile(const std::string& name) const override;

        bool Context(const std::string& name, molang::Value& out) override;
    };

}
