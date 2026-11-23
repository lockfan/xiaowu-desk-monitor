#pragma once

// JD7601 / EPD037A02 only. This sends controller commands, not a physical VCC cut.
// IO methods return transport status; neither command has a hardware sleep ACK.
struct PanelShutdown {
    bool power_off_sent = false;
    bool power_off_ready = false;
    bool sleep_sent = false;
};

template<class IO>
constexpr PanelShutdown shutdown_jd7601(IO &io) {
    PanelShutdown state{};
    state.power_off_sent = io.command(0x02) && io.data(0x00);
    // Allow the internal power-off sequence to settle even if BUSY is unreliable.
    io.pause(200);
    if (state.power_off_sent) state.power_off_ready = io.wait_power_off();
    // Still attempt sleep if power-off or its ready signal failed.
    state.sleep_sent = io.command(0x07) && io.data(0xA5);
    io.pause(20);
    io.park_bus();
    return state;
}

// UC8179 / GDEY075T7 only. Follow the vendor demo's VCOM, power-off and deep-sleep sequence.
template<class IO>
constexpr PanelShutdown shutdown_uc8179(IO &io) {
    PanelShutdown state{};
    state.power_off_sent = io.command(0x50) && io.data(0xF7) && io.command(0x02);
    if(!state.power_off_sent) { io.park_bus(); return state; }
    io.pause(200);
    state.power_off_ready = io.wait_power_off();
    // The datasheet forbids commands while BUSY. Do not send deep sleep after
    // an unconfirmed POWER_OFF; report the failure rather than claiming sleep.
    if(!state.power_off_ready) { io.park_bus(); return state; }
    state.sleep_sent = io.command(0x07) && io.data(0xA5);
    io.pause(20);
    io.park_bus();
    return state;
}
