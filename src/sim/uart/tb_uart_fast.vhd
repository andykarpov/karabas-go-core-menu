-- uart_tx -> uart_rx at 115200 and 921600 (75 MHz: 651 / 81 clocks a bit), and the rx against an
-- ideal 921600 line (the ESP), the baud switched between bytes. Prints "tb_uart_fast: 0 errors".
library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;

entity tb_uart_fast is end;

architecture sim of tb_uart_fast is
  constant T : time := 13.333 ns;
  signal clk : std_logic := '0';
  signal fast, dv, active, done, line_tx, rx_line, rx_dv, rx2_dv : std_logic := '0';
  signal tx_byte, rx_byte, rx2_byte : std_logic_vector(7 downto 0);
  signal ext : std_logic := '1';
  signal done_sim : boolean := false;
begin
  clk <= not clk after T / 2 when not done_sim;

  tx: entity work.uart_tx generic map (g_CLKS_PER_BIT => 651, g_CLKS_FAST => 81)
    port map (i_Clk => clk, i_Fast => fast, i_TX_DV => dv, i_TX_Byte => tx_byte,
              o_TX_Active => active, o_TX_Serial => line_tx, o_TX_Done => done);
  rx: entity work.uart_rx generic map (g_CLKS_PER_BIT => 651, g_CLKS_FAST => 81)
    port map (i_Clk => clk, i_Fast => fast, i_RX_Serial => line_tx, o_RX_DV => rx_dv, o_RX_Byte => rx_byte);
  rx2: entity work.uart_rx generic map (g_CLKS_PER_BIT => 651, g_CLKS_FAST => 81)
    port map (i_Clk => clk, i_Fast => '1', i_RX_Serial => ext, o_RX_DV => rx2_dv, o_RX_Byte => rx2_byte);

  process
    variable errors : integer := 0;
    procedure send(b : integer; f : std_logic) is
    begin
      fast <= f;
      tx_byte <= std_logic_vector(to_unsigned(b, 8));
      wait until rising_edge(clk);
      dv <= '1';
      wait until rising_edge(clk);
      dv <= '0';
      wait until rising_edge(clk) and rx_dv = '1';
      if rx_byte /= std_logic_vector(to_unsigned(b, 8)) then
        report "byte " & integer'image(b) & " fast " & std_logic'image(f) & " got " & integer'image(to_integer(unsigned(rx_byte)));
        errors := errors + 1;
      end if;
      wait until rising_edge(clk) and done = '1';
      wait for 20 * T;
    end procedure;
    -- an ESP at 921600 exactly (1085 ns a bit), the uart at 75 MHz / 81 (+0.5 %)
    procedure esp(b : integer; bit_t : time) is
      variable v : std_logic_vector(7 downto 0) := std_logic_vector(to_unsigned(b, 8));
    begin
      ext <= '0'; wait for bit_t;
      for i in 0 to 7 loop ext <= v(i); wait for bit_t; end loop;
      ext <= '1'; wait for bit_t;   -- one stop bit, the next start right after (back to back)
    end procedure;
  begin
    for i in 0 to 20 loop
      send((i * 37 + 5) mod 256, '0');
      send((i * 53 + 11) mod 256, '1');
    end loop;
    for k in 0 to 2 loop   -- 921600 -2 %, exact, +2 %
      for i in 0 to 63 loop
        esp((i * 29 + k) mod 256, 1085 ns * (98 + 2 * k) / 100);
      end loop;
    end loop;
    wait for 2 us;
    report "tb_uart_fast: " & integer'image(errors) & " errors" severity note;
    done_sim <= true;
    wait;
  end process;

  -- the ESP bytes checked as they come
  process
    variable n : integer := 0;
    variable k, i : integer;
  begin
    wait until rising_edge(clk) and rx2_dv = '1';
    k := n / 64; i := n mod 64;
    if rx2_byte /= std_logic_vector(to_unsigned((i * 29 + k) mod 256, 8)) then
      report "ESP byte " & integer'image(n) & " wrong" severity error;
    end if;
    n := n + 1;
    if n = 192 then report "ESP bytes: 192 received"; end if;
  end process;
end;
