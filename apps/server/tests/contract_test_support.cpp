#include "contract_test_support.hpp"

#include <cstddef>
#include <exception>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <nlohmann/json-schema.hpp>

namespace {

constexpr std::string_view kComponentsPrefix = "#/components/";
constexpr std::string_view kSchemasPrefix = "#/components/schemas/";

std::string unescape_pointer_token(std::string_view token) {
    std::string decoded;
    decoded.reserve(token.size());
    for (std::size_t index = 0U; index < token.size(); ++index) {
        if (token[index] == '~' && index + 1U < token.size()) {
            if (token[index + 1U] == '1') {
                decoded.push_back('/');
                ++index;
                continue;
            }
            if (token[index + 1U] == '0') {
                decoded.push_back('~');
                ++index;
                continue;
            }
        }
        decoded.push_back(token[index]);
    }
    return decoded;
}

void collect_component_refs(const nlohmann::json &node, std::vector<std::pair<std::string, std::string>> &refs) {
    if (node.is_object()) {
        if (const auto ref = node.find("$ref"); ref != node.end() && ref->is_string()) {
            const std::string_view value = ref->get_ref<const std::string &>();
            if (value.starts_with(kComponentsPrefix)) {
                const auto remainder = value.substr(kComponentsPrefix.size());
                const auto slash = remainder.find('/');
                if (slash != std::string_view::npos && slash > 0U && slash + 1U < remainder.size()) {
                    const auto group = remainder.substr(0U, slash);
                    const auto after_group = remainder.substr(slash + 1U);
                    const auto next_slash = after_group.find('/');
                    const auto key =
                        next_slash == std::string_view::npos ? after_group : after_group.substr(0U, next_slash);
                    if (!key.empty()) {
                        refs.emplace_back(unescape_pointer_token(group), unescape_pointer_token(key));
                    }
                }
            }
        }
        for (const auto &[name, child] : node.items()) {
            static_cast<void>(name);
            collect_component_refs(child, refs);
        }
    } else if (node.is_array()) {
        for (const auto &element : node) {
            collect_component_refs(element, refs);
        }
    }
}

nlohmann::json validation_root(const nlohmann::json &document, const nlohmann::json &schema) {
    auto root = schema;
    root["$schema"] = "http://json-schema.org/draft-07/schema#";
    const auto &all_components = document.at("components");
    nlohmann::json components = nlohmann::json::object();

    std::vector<const nlohmann::json *> pending{&schema};
    std::vector<std::pair<std::string, std::string>> refs;
    while (!pending.empty()) {
        const auto *current = pending.back();
        pending.pop_back();
        refs.clear();
        collect_component_refs(*current, refs);
        for (const auto &[group, key] : refs) {
            const auto group_it = all_components.find(group);
            if (group_it == all_components.end() || !group_it->is_object())
                continue;
            const auto target_it = group_it->find(key);
            if (target_it == group_it->end())
                continue;
            auto &dest_group = components[group];
            if (!dest_group.is_object())
                dest_group = nlohmann::json::object();
            if (dest_group.contains(key))
                continue;
            dest_group[key] = *target_it;
            pending.push_back(&(*target_it));
        }
    }

    if (!components.empty())
        root["components"] = std::move(components);
    return root;
}

axk::app::Result<void> validate_value(const nlohmann::json &document, const nlohmann::json &schema,
                                      const nlohmann::json &value) {
    try {
        nlohmann::json_schema::json_validator validator;
        validator.set_root_schema(validation_root(document, schema));
        static_cast<void>(validator.validate(value));
    } catch (const std::exception &) {
        return std::unexpected(
            axk::app::Error{"invalid_request", "request body does not match the declared OpenAPI schema"});
    }
    return {};
}

} // namespace

struct axk::server::OracleOpenApiValidator::Impl {
    explicit Impl(nlohmann::json value) : document(std::move(value)) {}

    [[nodiscard]] const nlohmann::json_schema::json_validator *named_validator(std::string_view schema_name) const {
        std::scoped_lock lock{mutex};
        if (const auto found = named_validators.find(schema_name); found != named_validators.end())
            return found->second.get();
        const auto &schemas = document.at("components").at("schemas");
        const std::string key{schema_name};
        const auto schema_it = schemas.find(key);
        if (schema_it == schemas.end())
            return nullptr;
        auto validator = std::make_unique<nlohmann::json_schema::json_validator>();
        validator->set_root_schema(validation_root(document, *schema_it));
        const auto [inserted, ok] = named_validators.emplace(key, std::move(validator));
        static_cast<void>(ok);
        return inserted->second.get();
    }

    [[nodiscard]] const nlohmann::json_schema::json_validator *inline_validator(const nlohmann::json &schema) const {
        const auto key = schema.dump();
        std::scoped_lock lock{mutex};
        if (const auto found = inline_validators.find(key); found != inline_validators.end())
            return found->second.get();
        auto validator = std::make_unique<nlohmann::json_schema::json_validator>();
        validator->set_root_schema(validation_root(document, schema));
        const auto [inserted, ok] = inline_validators.emplace(key, std::move(validator));
        static_cast<void>(ok);
        return inserted->second.get();
    }

    nlohmann::json document;
    mutable std::mutex mutex;
    mutable std::map<std::string, std::unique_ptr<nlohmann::json_schema::json_validator>, std::less<>> named_validators;
    mutable std::map<std::string, std::unique_ptr<nlohmann::json_schema::json_validator>, std::less<>>
        inline_validators;
};

axk::server::OracleOpenApiValidator::OracleOpenApiValidator(nlohmann::json document)
    : impl_(std::make_unique<Impl>(std::move(document))) {}

axk::server::OracleOpenApiValidator::~OracleOpenApiValidator() = default;

bool axk::server::OracleOpenApiValidator::validate(std::string_view schema_name, const nlohmann::json &value) const {
    const auto *validator = impl_->named_validator(schema_name);
    if (validator == nullptr)
        return false;
    try {
        static_cast<void>(validator->validate(value));
        return true;
    } catch (const std::exception &) {
        return false;
    }
}

bool axk::server::OracleOpenApiValidator::validate_schema(const nlohmann::json &schema,
                                                          const nlohmann::json &value) const {
    if (schema.is_object() && schema.size() == 1U) {
        if (const auto ref = schema.find("$ref"); ref != schema.end() && ref->is_string()) {
            const std::string_view ref_text = ref->get_ref<const std::string &>();
            if (ref_text.starts_with(kSchemasPrefix)) {
                const auto name = ref_text.substr(kSchemasPrefix.size());
                if (!name.empty() && name.find('/') == std::string_view::npos) {
                    return validate(unescape_pointer_token(name), value);
                }
            }
        }
    }
    const auto *validator = impl_->inline_validator(schema);
    if (validator == nullptr)
        return false;
    try {
        static_cast<void>(validator->validate(value));
        return true;
    } catch (const std::exception &) {
        return false;
    }
}

axk::app::Result<void> axk::server::validate_openapi_value(const nlohmann::json &document, std::string_view schema_name,
                                                           const nlohmann::json &value) {
    try {
        return validate_value(document, {{"$ref", "#/components/schemas/" + std::string{schema_name}}}, value);
    } catch (const std::exception &) {
        return std::unexpected(app::Error{"contract_error", "OpenAPI schema is not available"});
    }
}

axk::app::Result<void> axk::server::validate_openapi_schema(const nlohmann::json &document,
                                                            const nlohmann::json &schema, const nlohmann::json &value) {
    return validate_value(document, schema, value);
}
