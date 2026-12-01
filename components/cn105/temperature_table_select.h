#pragma once

#include "esphome/components/select/select.h"
#include "esphome/core/component.h"
#include <functional>
#include <string>

namespace esphome {

    /// Runtime selector for the Fahrenheit/Celsius lookup table.
    ///
    /// The YAML options `fahrenheit_compatibility` and
    /// `msz_a24na_setpoint_table` remain the compile-time defaults. This select
    /// lets a user switch tables while debugging a unit without reflashing.
    class TemperatureTableSelect : public select::Select, public Component {
    public:
        using CallbackFunction = std::function<void(const std::string& value)>;

        void setCallbackFunction(CallbackFunction&& callback) {
            this->callBackFunction = std::move(callback);
        }

    protected:
        void control(const std::string& value) override {
            if (this->callBackFunction) {
                this->callBackFunction(value);
            }
            this->publish_state(value);
        }

    private:
        CallbackFunction callBackFunction;
    };

}  // namespace esphome
