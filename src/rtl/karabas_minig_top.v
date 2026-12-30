`timescale 1ns / 1ps
`default_nettype none
/*-------------------------------------------------------------------------------------------------------------------
-- 
-- 
-- #       #######                                                 #                                               
-- #                                                               #                                               
-- #                                                               #                                               
-- ############### ############### ############### ############### ############### ############### ############### 
-- #             #               # #                             # #             #               # #               
-- #             # ############### #               ############### #             # ############### ############### 
-- #             # #             # #               #             # #             # #             #               # 
-- #             # ############### #               ############### ############### ############### ############### 
--                                                                                                                 
--         ####### ####### ####### #######                                         ############### ############### 
--                                                                                 #               #             # 
--                                                                                 #   ########### #             # 
--                                                                                 #             # #             # 
-- https://github.com/andykarpov/karabas-go                                        ############### ############### 
--
-- FPGA Boot menu core for Karabas-Go Mini rev.G
--
-- @author Andy Karpov <andy.karpov@gmail.com>
-- EU, 2026
------------------------------------------------------------------------------------------------------------------*/

// HW_ID3: defined in karabas_minig.xst. HW_ID4 (karabas_notebook.xst): the Karabas Notebook, a Mini G without the CF
// card (its lines are the LVDS panel, kg_lvds_panel, and the HyperRAM) and with p and n of HDMI swapped.

module karabas_minig_top (
    //---------------------------
    input wire            CLK_50MHZ,

    //---------------------------
    inout wire            UART_RX,
    inout wire            UART_TX,
    inout wire            UART_CTS,

    //---------------------------
    output wire [20:0]    MA,
    inout wire [15:0]     MD,
    output wire [1:0]     MWR_N,
    output wire [1:0]     MRD_N,

    //---------------------------
    output wire [1:0]     SDR_BA,
    output wire [12:0]    SDR_A,
    output wire           SDR_CLK,
    output wire [1:0]     SDR_DQM,
    output wire           SDR_WE_N,
    output wire           SDR_CAS_N,
    output wire           SDR_RAS_N,
    inout wire [15:0]     SDR_DQ,

    //---------------------------
    output wire           SD_CS_N,
    output wire           SD_CLK,
    output wire           SD_DI,
    input wire            SD_DO,
    input wire            SD_DET_N,

    //---------------------------
    input wire [7:0]      VGA_R,
    input wire [7:0]      VGA_G,
    input wire [7:0]      VGA_B,
    input wire            VGA_HS,
    input wire            VGA_VS,

    output wire [3:0]     TMDS_P,
    output wire [3:0]     TMDS_N,

    //---------------------------
    output wire           FT_SPI_CS_N,
    output wire           FT_SPI_SCK,
    input wire            FT_SPI_MISO,
    output wire           FT_SPI_MOSI,
    input wire            FT_INT_N,
    input wire            FT_CLK,
    input wire            FT_DE,
    output wire           FT_CLK_OUT,

    //---------------------------
`ifdef HW_ID4
    output wire           HR_CS_N,
    output wire [3:0]     LVDS_P,       // the panel: D0, D1, D2, CK
    output wire [3:0]     LVDS_N,
`else
    output wire [2:0]     WA,
    output wire [1:0]     WCS_N,
    output wire           WRD_N,
    output wire           WWR_N,
    output wire           WRESET_N,
    inout wire [15:0]     WD,
`endif

    //---------------------------    
    output wire           TAPE_OUT,
    input wire            TAPE_IN,
    
   //---------------------------
    output wire           DAC_BCK,
    output wire           DAC_WS,
    output wire           DAC_DAT,

    //---------------------------
    output wire           ADC_CLK,
    inout wire            ADC_BCK,
    inout wire            ADC_LRCK,
    input wire            ADC_DOUT,
    
    //---------------------------
    output wire           ESP32_SPI_CS_N,
    input wire            ESP32_PCM_BCK,
    input wire            ESP32_PCM_RLCK,
    input wire            ESP32_PCM_DAT,

    //---------------------------
    input wire            MCU_CS_N,
    input wire            MCU_SCK,
    input wire            MCU_MOSI,
    output wire           MCU_MISO,
    inout wire [5:0]      MCU_IO,  // [0] burst cs_n, [1] burst ready, [2] sd2 cs_n, [3] ft cs_n

    //---------------------------
    output wire           MIDI_TX,

    //---------------------------
    output wire           FLASH_CS_N,
    input wire            FLASH_DO,
    output wire           FLASH_DI,
    output wire           FLASH_SCK,
    output wire           FLASH_WP_N,
    output wire           FLASH_HOLD_N
);

// unused signals yet
assign FLASH_CS_N         = 1'b1;
assign FLASH_DI           = 1'b1;
assign FLASH_SCK          = 1'b0;
assign FLASH_WP_N         = 1'b1;
assign FLASH_HOLD_N       = 1'b1;
assign SDR_WE_N           = 1'b1;
assign SDR_CAS_N          = 1'b1;
assign SDR_RAS_N          = 1'b1;
`ifdef HW_ID4
assign HR_CS_N            = 1'b1;
`else
assign WCS_N              = 1'b1;
assign WRD_N              = 1'b1;
assign WWR_N              = 1'b1;
assign WRESET_N           = 1'b1;
assign WA                 = 3'b000;
`endif
// MIDI_TX: the thru of a USB MIDI keyboard (PORT 2 of kg_mcu2) to the SAM2695, below
wire [7:0] midi_data;
wire midi_wr;
assign TAPE_OUT           = 1'b0;
assign SDR_A              = 13'b0;
assign SDR_CLK            = 1'b1;
assign SDR_BA             = 2'b11;
assign SDR_DQM            = 2'b11;
assign ESP32_SPI_CS_N     = 1'b1;

// system clocks
wire clk_sys, clk_sys_pll, clk_8mhz, clk_cpu;
wire locked, areset;
wire signed [15:0] snd_out;   // the PCM sounds of menu_soc (clk_cpu)
wire snd_t;

// VCO 50 * 12 = 600 MHz, phase 0: clk_sys 40 MHz (/15: the audio, the ADC, the reset of HDMI; the pixel clock of
// 800 x 600), clk_8 8 MHz (/75: FT_CLK_OUT), clk_cpu 75 MHz (/8: the menu CPU, the SRAM, the MCU link, the ESP and
// MIDI uarts), 25 MHz (/24: the pixel clock of 640 x 480). The PLL outputs of 40 and 25 MHz have no BUFG in
// kg_pll: 40 MHz drives the BUFG of clk_sys, both the BUFGMUX of the pixel clock clk_pix (below).
// the clock pin: the Notebook has a second PLL on it. The pin (T8, bank 2) reaches the PLL of the lower half directly: that
// one is of the panel (its BUFPLL is in bank 2 too), the PLL of the core is in the upper half, through a BUFG (ucf)
`ifdef HW_ID4
wire clk50_pin, clk50;
IBUFG ibufg_clk50(.I(CLK_50MHZ), .O(clk50_pin));
BUFG bufg_clk50(.I(clk50_pin), .O(clk50));
`else
wire clk50 = CLK_50MHZ;
`endif
wire [5:0] pll_clk;
kg_pll #(
    .DIVCLK_DIVIDE(1), .CLKFBOUT_MULT(12),
    .CLKOUT0_DIVIDE(15), .CLKOUT1_DIVIDE(75), .CLKOUT2_DIVIDE(8), .CLKOUT3_DIVIDE(24),
    .BUFG_MASK(6'b000110),
`ifdef HW_ID4
    .IBUFG(0)
`else
    .IBUFG(1)
`endif
) pll (
    .clk_in              (clk50),
    .rst                 (1'b0),
    .clk_out             (pll_clk),
    .locked              (locked)
);
assign clk_sys_pll = pll_clk[0];
assign clk_8mhz = pll_clk[1];
assign clk_cpu = pll_clk[2];
BUFG bufg_clk_sys(.I(clk_sys_pll), .O(clk_sys));
assign areset = ~locked;

// the pixel clock: 25 MHz (640 x 480) or 40 MHz (800 x 600) by the VMODE register of the CPU (clk_cpu), through a
// flip-flop of clk_sys. The BUFGMUX switches without a glitch (both inputs run); its select is a net of its own,
// out of the timing analysis (ucf). hdmi_top resets its 5x DCM on a change.
wire vmode;                       // menu_soc, clk_cpu
wire vmode_sys;
kg_sync #(.W(1)) sync_vmode (.clk(clk_sys), .d(vmode), .q(vmode_sys));
(* KEEP = "TRUE" *) wire pix_sel = vmode_sys;
wire clk_pix;
BUFGMUX bufgmux_pix(.I0(pll_clk[3]), .I1(clk_sys_pll), .O(clk_pix), .S(pix_sel));

// the reset of the clk_cpu side, synchronous to it
reg [1:0] areset_cpu = 2'b11;
always @(posedge clk_cpu) areset_cpu <= { areset_cpu[0], areset };
wire reset_cpu = areset_cpu[1];

// ft clk 8mhz out
ODDR2 u_ft_clk (.Q(FT_CLK_OUT), .C0(clk_8mhz), .C1(~clk_8mhz), .CE(1'b1), .D0(1'b1), .D1(1'b0), .R(1'b0), .S(1'b0));

// MCU_SCK on a global buffer (as tsconf: on local routing the flip-flops of the SPI receiver had several ns of
// clock skew). The SCK passed to the FT812 is taken before the BUFG, a BUFG drives clock pins only.
wire mcu_sck_ibufg, mcu_sck;
IBUFG ibufg_mcu_sck(.I(MCU_SCK), .O(mcu_sck_ibufg));
BUFG bufg_mcu_sck(.I(mcu_sck_ibufg), .O(mcu_sck));

// ft control signals / mcu only access
// kg_mcu2 runs on clk_cpu: its DVI setting into clk_sys first (hdmi_top takes clk_sys registers). The FT812 video
// (FT_VGA_ON) is not used: the boot core shows its own menu only.
reg [1:0] dvi_only_s = 2'b00;
always @(posedge clk_sys) dvi_only_s <= { dvi_only_s[0], dvi_only };
assign FT_SPI_CS_N = mcu_ft_spi_on ? mcu_ft_cs_n : 1'b1;
assign FT_SPI_SCK = mcu_ft_spi_on ? mcu_sck_ibufg : 1'b1;
// the SD2 pass-through takes the IBUFG output too (a BUFG does not drive a pad)
assign SD_CLK = mcu_sck_ibufg;
assign FT_SPI_MOSI = mcu_ft_spi_on ? mcu_ft_mosi : 1'b1;

// the video of the menu: the bitmap OSD over the background (below)
wire [7:0] osd_r, osd_g, osd_b;
wire video_hs, video_vs, video_de;

// hdmi: the syncs of 640 x 480 are negative (mode_pix 0), those of 800 x 600 positive
wire mode_pix;                    // menu_video: vmode in clk_pix
`ifdef HW_ID4
localparam TMDS_INVERT = 1;
`else
localparam TMDS_INVERT = 0;
`endif
hdmi_top #(.SAMPLERATE(48000), .CLKRATE(40000000), .INVERT(TMDS_INVERT)) hdmi_top(
    .clk_pix            (clk_pix),
    .clk_ref            (clk_sys),
    .mode               (vmode_sys),
    .reset              (areset),

    .vga_rgb            ({osd_r[7:0], osd_g[7:0], osd_b[7:0]}),
    .vga_hs             (video_hs ^ ~mode_pix),
    .vga_vs             (video_vs ^ ~mode_pix),
    .vga_de             (video_de),

    .audio_en           (~dvi_only_s[1]),
    .audio_l            (audio_mix_l),
    .audio_r            (audio_mix_r),

    .tmds_p             (TMDS_P),
    .tmds_n             (TMDS_N)
);

// ------- PCM1808 ADC ---------
wire signed [23:0] adc_l, adc_r;
i2s_transceiver adc(
    .reset_n            (~areset),
    .mclk               (clk_sys),
    .sclk               (ADC_BCK),
    .ws                 (ADC_LRCK),
    .sd_tx              (),
    .sd_rx              (ADC_DOUT),
    .l_data_tx          (24'b0),
    .r_data_tx          (24'b0),
    .l_data_rx          (adc_l),
    .r_data_rx          (adc_r)
);

// ------- ADC_CLK output buf
ODDR2 oddr_adc2(.Q(ADC_CLK), .C0(clk_sys), .C1(~clk_sys), .CE(1'b1), .D0(1'b1), .D1(1'b0), .R(1'b0), .S(1'b0));

// ------- audio mix
// the PCM sounds of the menu (menu_sound, clk_cpu: a value with each snd_t toggle) added to the ADC
// (the SAM2695 and the line in) with saturation
reg [2:0] snd_t_s = 3'd0;
reg signed [15:0] snd_s = 16'sd0;
always @(posedge clk_sys) begin
    snd_t_s <= { snd_t_s[1:0], snd_t };
    if (snd_t_s[2] != snd_t_s[1]) snd_s <= snd_out;   // stable: it changed with the toggle
end
function [15:0] sat_add16(input [15:0] a, input [15:0] b);
    reg signed [16:0] s;
    begin
        s = $signed({ a[15], a }) + $signed({ b[15], b });
        sat_add16 = (s > 17'sd32767) ? 16'h7FFF : (s < -17'sd32768) ? 16'h8000 : s[15:0];
    end
endfunction
wire [15:0] audio_mix_l = sat_add16(adc_l[23:8], snd_s);
wire [15:0] audio_mix_r = sat_add16(adc_r[23:8], snd_s);

// ------- DAC --------------
kg_pcm5102 #(.DIV_BITS(2)) PCM5102(
    .clk                (clk_sys),
    .reset              (areset),
    .left               (audio_mix_l),
    .right              (audio_mix_r),
    .din                (DAC_DAT),
    .bck                (DAC_BCK),
    .lrck               (DAC_WS)
);

//---------- MCU ------------
// MCU link v2 (karabas-go-firmware docs/link_v2.md, kg_mcu2): INT on IO1, the bitmap OSD, PORT 1
// the ESP8266, PORT 2 MIDI IN (caps bit 9), the FT812 and the SD2 slot passed through
wire mcu_ft_spi_on, mcu_ft_vga_on, mcu_ft_mosi, mcu_ft_cs_n;
wire [7:0] esp_uart_rx_data, esp_uart_tx_data;
wire esp_uart_rx_wr, esp_uart_rx_ack, esp_uart_tx_wr;
wire dvi_only;
wire mcu_int;
assign MCU_IO[1] = mcu_int;
assign MCU_IO[0] = 1'bz;
assign MCU_IO[5:2] = 4'bzzzz;

// HID and the loader of kg_mcu2 for menu_soc
wire [55:0] kbd;
wire kbd_wr, ms_wr;
wire [7:0] ms_x, ms_y, ms_z, ms_b;
wire [15:0] joy_l, joy_r;
wire [1:0] ld_kind;
wire ld_active, ld_end, ld_wr, ld_ready;
wire [31:0] ld_addr;
wire [7:0] ld_data;
// the RPC mailbox of kg_mcu2 (target 08) for menu_soc
wire [10:0] rpc_a;
wire rpc_we;
wire [7:0] rpc_wd, rpc_rd;
wire osd_wr, osd_en, osd_zoom;
wire [11:0] osd_waddr;
wire [7:0] osd_wdata;
wire [23:0] osd_fg, osd_bg;
wire [1:0] osd_alpha, osd_place;
wire [4:0] osd_px, osd_ph;
wire [3:0] osd_py;
wire [5:0] osd_pw;
wire [31:0] port_out_data;
wire [3:0] port_out_wr, port_in_full;

// the ESP: its byte is held until the ack; taken when port 1 has room, or by the menu CPU while it
// has the uart (esp_own: Setup > Wi-Fi, NTP sync; the MCU gets nothing meanwhile)
wire esp_own, esp_fast, cpu_esp_ack, cpu_esp_wr;
wire [7:0] cpu_esp_data;
wire esp_in_wr = esp_uart_rx_wr && !port_in_full[1] && !esp_own;
assign esp_uart_rx_ack = esp_own ? cpu_esp_ack : esp_in_wr;
assign esp_uart_tx_data = esp_own ? cpu_esp_data : port_out_data[15:8];
assign esp_uart_tx_wr = esp_own ? cpu_esp_wr : port_out_wr[1];
// MIDI: the keyboard of PORT 2 and the sounds of the menu CPU, switched at whole messages
wire [7:0] cpu_midi_data;
wire cpu_midi_wr, cpu_midi_full, kb_midi_ready;
menu_midi_mux midi_mux (
    .clk(clk_cpu),
    .kb_data(port_out_data[23:16]), .kb_wr(port_out_wr[2]), .kb_ready(kb_midi_ready),
    .cpu_data(cpu_midi_data), .cpu_wr(cpu_midi_wr), .cpu_full(cpu_midi_full),
    .tx_data(midi_data), .tx_wr(midi_wr)
);

`ifdef HW_ID4
localparam [15:0] CORE_CAPS = 16'h1210;    // bit 12: the core drives the panel from INIT 0 to INIT 1
`else
localparam [15:0] CORE_CAPS = 16'h0210;
`endif
wire core_busy;                            // SYS INIT, 1 from the start
kg_mcu2 #(
    .CAPS(CORE_CAPS), .SW_N(2), .CS_FILTER(3), // CAPS bit 9 MIDI IN, bit 4 the core drives LD_READY (the menu program is loaded into the SRAM)
    .ENABLE_OSD(1), .ENABLE_PORTS(4'b0110), .PORT_IN_AW(6),
    .ENABLE_FT(1), .ENABLE_SD2(1),
    .ENABLE_RPC(1), .RPC_SERVICES(16'h002F)    // SYS, CFG, CORES, HID, UPDATE (karabas-go-firmware docs/link_v2.md 5.9)
) mcu(
    .CLK(clk_cpu), .N_RESET(~reset_cpu),
    .MCU_SCK(mcu_sck), .MCU_MOSI(MCU_MOSI), .MCU_MISO(MCU_MISO), .MCU_SS(MCU_CS_N), .MCU_INT(mcu_int),
    .MCU_SPI_FT_SS(MCU_IO[3]), .MCU_SPI_SD2_SS(MCU_IO[2]),

    .SW(), .SW_WR(), .SW_INDEX(), .SW_VALUE(), .HW_ID(), .DVI_ONLY(dvi_only), .CORE_BUILD(), .FW_BUILD(),
    .BUSY(core_busy), .BTNS(), .RELOAD_REQ(1'b0), .RELOAD_CORE(8'd0),
    .KBD(kbd), .KBD_WR(kbd_wr), .PS2_CODE(), .PS2_KIND(), .PS2_WR(), .MS_X(ms_x), .MS_Y(ms_y), .MS_Z(ms_z),
    .MS_B(ms_b), .MS_WR(ms_wr), .JOY_L(joy_l), .JOY_R(joy_r), .JOY_WR(), .PS2_CMD(16'h0000), .PS2_CMD_WR(1'b0),
    .LD_KIND(ld_kind), .LD_SLOT(), .LD_SIZE(), .LD_START(), .LD_ACTIVE(ld_active), .LD_END(ld_end),
    .LD_ADDR(ld_addr), .LD_DATA(ld_data), .LD_WR(ld_wr), .LD_READY(ld_ready),

    .OSD_WR(osd_wr), .OSD_WADDR(osd_waddr), .OSD_WDATA(osd_wdata), .OSD_EN(osd_en),
    .OSD_FG(osd_fg), .OSD_BG(osd_bg), .OSD_ALPHA(osd_alpha), .OSD_PX(osd_px), .OSD_PY(osd_py),
    .OSD_PW(osd_pw), .OSD_PH(osd_ph), .OSD_PLACE(osd_place), .OSD_ZOOM(osd_zoom),

    .SDC_IMG_MOUNTED(), .SDC_IMG_SIZE(), .SDC_RD(8'd0), .SDC_WR(8'd0), .SDC_SECTOR(32'd0),
    .SDC_BUSY(), .SDC_DONE(), .SDC_ERROR(), .SDC_SLOT(), .SDC_BYTE_IN_STROBE(), .SDC_BYTE_ADDR(),
    .SDC_BYTE_IN_DATA(), .SDC_BYTE_OUT_DATA(8'd0), .IMG_WP(), .IMG_PHYS_WR(), .IMG_PHYS(),
    .IMG_FLUSH(), .FDD_CHNG_WR(), .FDD_CHNG(), .FDD_CHNG_REQ(1'b0), .FDD_CHNG_DS(2'd0), .IMG_ACTIVE(),

    .PORT_OUT_DATA(port_out_data), .PORT_OUT_WR(port_out_wr), .PORT_OUT_READY({ 1'b1, kb_midi_ready, 2'b11 }),
    .PORT_IN_DATA({ 16'd0, esp_uart_rx_data, 8'd0 }), .PORT_IN_WR({ 2'b00, esp_in_wr, 1'b0 }),
    .PORT_IN_FULL(port_in_full), .PORT_CFG(128'd0), .PORT_STAT(), .PORT_STAT_WR(),

    .FT_SPI_ON(mcu_ft_spi_on), .FT_VGA_ON(mcu_ft_vga_on), .FT_RESET(), .FT_SCK(), .FT_MOSI(mcu_ft_mosi),
    .FT_MISO(FT_SPI_MISO), .FT_CS_N(mcu_ft_cs_n),
    .RPC_A(rpc_a), .RPC_WE(rpc_we), .RPC_WD(rpc_wd), .RPC_RD(rpc_rd),
    .SD2_SCK(), .SD2_MOSI(SD_DI), .SD2_MISO(SD_DO), .SD2_CS_N(SD_CS_N)
);

//--------- MIDI thru -------
// the bytes of a USB MIDI keyboard (PORT 2) to the SAM2695 at 31250 baud: the keyboard plays
// the synth of the board in the menu (karabas-go-firmware docs/usb_midi_plan.md)
kg_midi_tx #(.CLK_HZ(75000000)) midi_thru(
	.clk(clk_cpu), .data(midi_data), .wr(midi_wr), .overflow(), .tx(MIDI_TX)
);

//--------- ESP8266 UART -------
esp8266 #(.CLKS_PER_BIT(651), .CLKS_FAST(81)) esp8266(    // 75 MHz / 115200; / 921600 (+0.5 %) while the CPU has it fast
    .FAST               (esp_own && esp_fast),
    .CLK                (clk_cpu),
    .RESET              (reset_cpu),

    .ESP_UART_RX_DATA   (esp_uart_rx_data),
    .ESP_UART_RX_WR     (esp_uart_rx_wr),
    .ESP_UART_RX_ACK    (esp_uart_rx_ack),
    .ESP_UART_TX_DATA   (esp_uart_tx_data),
    .ESP_UART_TX_WR     (esp_uart_tx_wr),

    .UART_RX            (UART_RX),
    .UART_TX            (UART_TX),
    .UART_CTS           (UART_CTS)
);

//--------- the menu computer ---------
// menu_soc (docs/PLAN.md): VexRiscv, its program loaded from the ROMs of boot.kg into the SRAM, the frame buffers
// in the SRAM; it clears the SRAM after the PLL lock (every core starts with clean memory)
wire vid_req, vid_we, pal_we, fb_sel, fb_shown, frame_t, fb_show;
wire [20:0] vid_adr;
wire [8:0] vid_len, vid_wa;
wire [15:0] vid_wd;
wire [8:0] pal_wa;
wire [27:0] pal_wd;
wire [23:0] grad_top, grad_bot;
wire [15:0] sram_do, sram_oe_n;

menu_soc soc (
    .clk(clk_cpu), .reset(reset_cpu),
    .ld_kind(ld_kind), .ld_active(ld_active), .ld_end(ld_end), .ld_addr(ld_addr), .ld_data(ld_data),
    .ld_wr(ld_wr), .ld_ready(ld_ready),
    .kbd(kbd), .kbd_wr(kbd_wr), .ms_x(ms_x), .ms_y(ms_y), .ms_z(ms_z), .ms_b(ms_b), .ms_wr(ms_wr), .joy_l(joy_l), .joy_r(joy_r),
    .vid_req(vid_req), .vid_adr(vid_adr), .vid_len(vid_len), .vid_we(vid_we), .vid_wa(vid_wa), .vid_wd(vid_wd),
    .pal_we(pal_we), .pal_wa(pal_wa), .pal_wd(pal_wd), .fb_sel(fb_sel), .fb_shown(fb_shown),
    .frame_t(frame_t), .show(fb_show), .vmode(vmode), .grad_top(grad_top), .grad_bot(grad_bot),
    .snd_out(snd_out), .snd_t(snd_t),
    .midi_data(cpu_midi_data), .midi_wr(cpu_midi_wr), .midi_full(cpu_midi_full),
    .esp_rx_data(esp_uart_rx_data), .esp_rx_valid(esp_uart_rx_wr && esp_own), .esp_rx_ack(cpu_esp_ack),
    .esp_tx_data(cpu_esp_data), .esp_tx_wr(cpu_esp_wr), .esp_own(esp_own), .esp_fast(esp_fast),
    .rpc_a(rpc_a), .rpc_we(rpc_we), .rpc_wd(rpc_wd), .rpc_rd(rpc_rd),
    .dbg_uart(), .dbg_uart_wr(), .cpu_run(),
    .MA(MA), .MD_I(MD), .MD_O(sram_do), .MD_OE_N(sram_oe_n), .MWR_N(MWR_N), .MRD_N(MRD_N)
);
genvar gi;
generate for (gi = 0; gi < 16; gi = gi + 1) begin : g_md
    assign MD[gi] = sram_oe_n[gi] ? 1'bz : sram_do[gi];
end endgenerate

//--------- video ---------
// the frame buffer of the CPU (640 x 480 or 800 x 600, VMODE), 4 clocks after its counters
wire [27:0] fb_rgba;
wire fb_on, vga_hs, vga_vs, vga_de;
menu_video video (
    .clk_cpu(clk_cpu),
    .vid_req(vid_req), .vid_adr(vid_adr), .vid_len(vid_len), .vid_we(vid_we), .vid_wa(vid_wa), .vid_wd(vid_wd),
    .pal_we(pal_we), .pal_wa(pal_wa), .pal_wd(pal_wd), .show(fb_show), .vmode(vmode), .fb_sel(fb_sel), .fb_shown(fb_shown),
    .frame_t(frame_t),
    .clk_pix(clk_pix), .rgba(fb_rgba), .show_o(fb_on), .mode_o(mode_pix), .hs(vga_hs), .vs(vga_vs), .de(vga_de)
);

//--------- background ---------
// black while the CPU shows nothing (the load of its program, the wait for RPC): no colour before the one of
// karabas.ini (the blue glow of menu_bg was seen before the menu); else the FT812 gradient of menu_compose,
// the frame buffer blended over it
wire [23:0] bg_rgb;
wire bg_hs, bg_vs, bg_de;
menu_compose compose(
    .clk(clk_pix), .mode(mode_pix), .rgba_i(fb_rgba), .show_i(fb_on), .hs_i(vga_hs), .vs_i(vga_vs), .de_i(vga_de),
    .glow_i(24'd0), .grad_top(grad_top), .grad_bot(grad_bot),
    .rgb_o(bg_rgb), .hs_o(bg_hs), .vs_o(bg_vs), .de_o(bg_de)
);

//--------- OSD --------------
// the screen of the menu is the bitmap OSD over the background, scale 2 (512 x 256 of 640 x 480 or 800 x 600);
// HDMI takes the syncs as they come out of the overlay (2 clocks later)
kg_l2_osd_overlay #(.SCALE(2)) overlay(
    .wclk(clk_cpu), .osd_wr(osd_wr), .osd_waddr(osd_waddr), .osd_wdata(osd_wdata), .osd_en(osd_en),
    .osd_fg(osd_fg), .osd_bg(osd_bg), .osd_alpha(osd_alpha), .osd_px(osd_px), .osd_py(osd_py),
    .osd_pw(osd_pw), .osd_ph(osd_ph), .osd_place(osd_place), .osd_zoom(osd_zoom),
    .clk(clk_pix), .rgb_i(bg_rgb), .hs_i(bg_hs), .vs_i(bg_vs), .de_i(bg_de),
    .rgb_o({ osd_r, osd_g, osd_b }), .hs_o(video_hs), .vs_o(video_vs), .de_o(video_de)
);

//--------- the panel of the Notebook ---------
// the same picture as HDMI, scaled to 1024 x 768 (kg_panel_scaler: the numbers of the two modes). 640 x 480 needs 24
// lines of the ring (its frame has more lines than the panel takes): 2 x 8K x 24 bits, 24 block RAMs
`ifdef HW_ID4
kg_lvds_panel #(
    .BITS(8), .BANK_AW(13),
    .M640_HTOT(2074), .M640_LINES(810), .M640_DELAY(11000), .M640_RING(12),
    .M800_HTOT(2062), .M800_LINES(804), .M800_DELAY(6000), .M800_RING(2)
) panel (
    .clk50(clk50_pin), .on(~core_busy), .sclk(clk_pix), .s_rgb({ osd_r, osd_g, osd_b }), .s_de(video_de),
    .lvds_p(LVDS_P), .lvds_n(LVDS_N), .locked()
);
`endif

endmodule
