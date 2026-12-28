/* SPDX-License-Identifier: BSD-2-Clause */
/* Opt-in CPH2205 wiring fixture. No identifiers or calibration data. */
/ {
  soc {
    tp_clk: clock-reset-controller@10001000 {
      #clock-cells = <1>;
    };
    tp_gpio: pinctrl@10005000 {
      gpio-controller;
      #gpio-cells = <2>;
      tp_mode: i2cmode_default {
        pins_cmd_dat { pinmux = <0x3301 0x3401>; };
      };
    };
    i2c0@11007000 {
      compatible = "mediatek,i2c";
      id = <0>;
      status = "okay";
      reg = <0 0x11007000 0 0x1000>, <0 0x11000080 0 0x80>;
      clocks = <&tp_clk 11>, <&tp_clk 43>;
      clock-frequency = <400000>;
      clock-div = <5>;
      scl-gpio-id = <51>;
      sda-gpio-id = <52>;
      mediatek,use-open-drain;
      pinctrl-5 = <&tp_mode>;
      #address-cells = <1>;
      #size-cells = <0>;
      Focaltech@38 {
        compatible = "focaltech,fts";
        chip-name = "FT3518";
        reg = <0x38>;
        enable2v8_gpio = <&tp_gpio 4 1>;
        reset-gpio = <&tp_gpio 58 0>;
        irq-gpio = <&tp_gpio 1 0x2002>;
        touchpanel,max-num-support = <10>;
        touchpanel,panel-coords = <4320 9600>;
        touchpanel,display-coords = <1080 2400>;
        high_resolution_support;
      };
    };
  };
};
