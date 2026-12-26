#include "uncrafting/ScreenModel.h"

#include "uncrafting/Common.h"

namespace uncrafting::screen {

namespace {

nlohmann::json slotToJson(Slot const& s) {
    return nlohmann::json{{"type", s.type}, {"count", s.count}, {"damage", s.damage}};
}

Slot slotFromJson(nlohmann::json const& j) {
    Slot s;
    if (j.is_object()) {
        if (auto it = j.find("type"); it != j.end() && it->is_string()) s.type = it->get<std::string>();
        if (auto it = j.find("count"); it != j.end() && it->is_number_integer()) s.count = it->get<int>();
        if (auto it = j.find("damage"); it != j.end() && it->is_number_integer()) s.damage = it->get<int>();
    }
    return s;
}

template <std::size_t N>
nlohmann::json slotsToJson(std::array<Slot, N> const& slots) {
    auto arr = nlohmann::json::array();
    for (auto const& s : slots) arr.push_back(slotToJson(s));
    return arr;
}

template <std::size_t N>
void slotsFromJson(nlohmann::json const& j, std::array<Slot, N>& slots) {
    slots.fill(Slot{});
    if (!j.is_array()) return;
    for (std::size_t i = 0; i < N && i < j.size(); ++i) slots[i] = slotFromJson(j[i]);
}

} // namespace

nlohmann::json RecipeView::toJson() const {
    return nlohmann::json{{"id", id}, {"resultCount", resultCount}, {"grid", slotsToJson(grid)}};
}

RecipeView RecipeView::fromJson(nlohmann::json const& j) {
    RecipeView r;
    if (!j.is_object()) return r;
    if (auto it = j.find("id"); it != j.end() && it->is_string()) r.id = it->get<std::string>();
    if (auto it = j.find("resultCount"); it != j.end() && it->is_number_integer()) r.resultCount = it->get<int>();
    if (auto it = j.find("grid"); it != j.end()) slotsFromJson(*it, r.grid);
    return r;
}

nlohmann::json Model::toJson() const {
    auto recipesJson = nlohmann::json::array();
    for (auto const& r : recipes) recipesJson.push_back(r.toJson());
    return nlohmann::json{
        {"session", session},
        {"inputType", inputType},
        {"inputCount", inputCount},
        {"inputDamage", inputDamage},
        {"inputDurabilityBlocked", inputDurabilityBlocked},
        {"recipes", std::move(recipesJson)},
        {"inventory", slotsToJson(inventory)},
        {"cursor", slotToJson(cursor)},
    };
}

Model Model::fromJson(nlohmann::json const& j) {
    Model m;
    if (!j.is_object()) return m;
    if (auto it = j.find("session"); it != j.end() && it->is_number_integer()) m.session = it->get<std::uint32_t>();
    if (auto it = j.find("inputType"); it != j.end() && it->is_string()) m.inputType = it->get<std::string>();
    if (auto it = j.find("inputCount"); it != j.end() && it->is_number_integer()) m.inputCount = it->get<int>();
    if (auto it = j.find("inputDamage"); it != j.end() && it->is_number_integer()) m.inputDamage = it->get<int>();
    if (auto it = j.find("inputDurabilityBlocked"); it != j.end() && it->is_boolean()) {
        m.inputDurabilityBlocked = it->get<bool>();
    }
    if (auto it = j.find("recipes"); it != j.end() && it->is_array()) {
        for (auto const& r : *it) m.recipes.push_back(RecipeView::fromJson(r));
    }
    if (auto it = j.find("inventory"); it != j.end()) slotsFromJson(*it, m.inventory);
    if (auto it = j.find("cursor"); it != j.end()) m.cursor = slotFromJson(*it);
    return m;
}

} // namespace uncrafting::screen
