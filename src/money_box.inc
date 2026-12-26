// The balance in a box like the workbench's (a dark pill, the green $ disc, the amount on the right), and under it what
// the next click costs; both red when the balance doesn't cover it. x: left edge, y: middle. Kept apart for
// tools/hud_preview.
void money_box(float x, float y, float k, int64_t cash, int cost) {
    using namespace glui;
    const std::string have = hud_dollars(cash);
    const float hs = 19 * k, H = std::floor(40 * k), pad = std::floor(12 * k), d = std::floor(20 * k);
    const float tw = text_width(have.c_str(), hs, Weight::Regular);
    const float W = std::floor(std::fmax(150 * k, pad + d + 16 * k + tw + 1.4f * pad));
    const bool low = cost > cash;
    const float top = std::floor(y - H * 0.5f);
    x = std::floor(x);
    rect(x, top, W, H, H * 0.5f, rgb(0x2a2725, 0.95f), low ? 2.f : 1.f, low ? rgb(0xff6a5a) : rgb(0xffffff, 0.1f));
    const float cy = top + H * 0.5f;
    rect(x + pad, cy - d * 0.5f, d, d, d * 0.5f, rgb(0x2fe573));
    text("$", x + pad + d * 0.5f, cy + 0.35f * 17 * k, 17 * k, Weight::Semibold, rgb(0x1c1a19), Align::Center);
    text(have.c_str(), x + W - 1.4f * pad, cy + 0.35f * hs, hs, Weight::Regular, low ? rgb(0xff6a5a) : rgb(0xe8e4e0), Align::Right);
    if (cost < 0) return;
    const std::string c = (low ? "not enough: costs " : "costs ") + hud_dollars(cost);
    const float cs = 14 * k, ct = top + H + std::floor(4 * k), ch = std::floor(22 * k);
    rect(x, ct, std::floor(text_width(c.c_str(), cs, Weight::Regular) + 2 * pad), ch, ch * 0.5f, rgb(0x161614, 0.8f));
    text(c.c_str(), x + pad, ct + ch * 0.5f + 0.35f * cs, cs, Weight::Regular, low ? rgb(0xff6a5a) : rgb(0xb8d8a0));
}
