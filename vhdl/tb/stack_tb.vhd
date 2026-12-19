--------------------------------------------------------------------------------------------------
--
-- Testbench for stack.vhd
--
-- Drives the stack with a long random sequence of push, pop, load_sp, reset and idle
-- cycles (one operation at a time, as the control logic will), and checks sp_out and
-- data_out after every clock edge against a simple reference model: an array and a
-- pointer.  data_out is only checked when the model's top location has been written
-- since reset, because RAM contents are undefined until then.
--
-- A few directed sequences run first: push/pop back to back, wrap-around at 00/FF,
-- load_sp, and idle cycles after a push (the bypass register) and after a pop.
--
-- Run with GHDL (VHDL-2008):
--     ghdl -a --std=08 ../rtl/stack.vhd stack_tb.vhd
--     ghdl -r --std=08 stack_tb
--
--------------------------------------------------------------------------------------------------

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use ieee.math_real.all;

entity stack_tb is
end entity;

architecture sim of stack_tb is

    constant PERIOD   : time    := 10 ns;
    constant N_RANDOM : natural := 200000;

    signal clock    : std_logic := '0';
    signal reset    : std_logic := '0';
    signal push     : std_logic := '0';
    signal pop      : std_logic := '0';
    signal load_sp  : std_logic := '0';
    signal sp_in    : std_logic_vector(7 downto 0)  := (others => '0');
    signal data_in  : std_logic_vector(15 downto 0) := (others => '0');
    signal sp_out   : std_logic_vector(7 downto 0);
    signal data_out : std_logic_vector(15 downto 0);

    signal done : boolean := false;

begin

    dut : entity work.stack
        port map (
            clock    => clock,
            reset    => reset,
            push     => push,
            pop      => pop,
            load_sp  => load_sp,
            sp_in    => sp_in,
            data_in  => data_in,
            sp_out   => sp_out,
            data_out => data_out
        );

    clock <= not clock after PERIOD / 2 when not done;

    stimulus : process

        type mem_t   is array(0 to 255) of std_logic_vector(15 downto 0);
        type valid_t is array(0 to 255) of boolean;

        variable mem    : mem_t;
        variable valid  : valid_t;
        variable msp    : natural range 0 to 255 := 255;
        variable errors : natural := 0;
        variable checks : natural := 0;
        variable s1, s2 : positive := 42;
        variable r      : real;
        variable value  : natural;

        -- Apply one operation for one clock cycle, update the model, then check.
        procedure op(kind : string; arg : natural := 0) is
        begin
            reset <= '0'; push <= '0'; pop <= '0'; load_sp <= '0';
            if kind = "reset" then
                reset <= '1';
            elsif kind = "push " then
                push <= '1';
                data_in <= std_logic_vector(to_unsigned(arg, 16));
            elsif kind = "pop  " then
                pop <= '1';
            elsif kind = "load " then
                load_sp <= '1';
                sp_in <= std_logic_vector(to_unsigned(arg, 8));
            end if;
            wait until rising_edge(clock);
            -- model
            if kind = "reset" then
                msp := 255;
                valid := (others => false);
            elsif kind = "push " then
                msp := (msp + 1) mod 256;
                mem(msp) := std_logic_vector(to_unsigned(arg, 16));
                valid(msp) := true;
            elsif kind = "pop  " then
                msp := (msp + 255) mod 256;
            elsif kind = "load " then
                msp := arg;
            end if;
            reset <= '0'; push <= '0'; pop <= '0'; load_sp <= '0';
            wait for 1 ns;                       -- let the outputs settle after the edge
            checks := checks + 1;
            if to_integer(unsigned(sp_out)) /= msp then
                errors := errors + 1;
                report "sp_out " & to_hstring(sp_out) & " expected " &
                       to_hstring(to_unsigned(msp, 8)) & " after " & kind severity error;
            end if;
            if valid(msp) and data_out /= mem(msp) then
                errors := errors + 1;
                report "data_out " & to_hstring(data_out) & " expected " &
                       to_hstring(mem(msp)) & " at SP " & to_hstring(to_unsigned(msp, 8)) &
                       " after " & kind severity error;
            end if;
        end procedure;

    begin
        wait until rising_edge(clock);

        -- Directed tests ------------------------------------------------------------------
        op("reset");
        op("push ", 16#1111#);                -- first push lands at 00
        op("idle ");                          -- bypass register holds the pushed value
        op("idle ");
        op("push ", 16#2222#);
        op("push ", 16#3333#);
        op("pop  ");                          -- back to 2222, read from RAM
        op("idle ");
        op("pop  ");                          -- 1111
        op("push ", 16#4444#);                -- push straight after pop
        op("pop  ");                          -- pop straight after push
        op("pop  ");                          -- to FF (empty)
        op("pop  ");                          -- underflow wraps to FE
        for i in 0 to 299 loop                -- fill past 256: SP wraps FF -> 00
            op("push ", 16#A000# + i);
        end loop;
        for i in 0 to 299 loop                -- and back down
            op("pop  ");
        end loop;
        op("load ", 16#80#);                  -- jump the pointer, read that location
        op("push ", 16#5555#);
        op("load ", 16#80#);
        op("load ", 16#81#);                  -- the value just pushed, now from RAM

        report "directed tests: " & integer'image(checks) & " checks, " &
               integer'image(errors) & " errors";

        -- Random tests --------------------------------------------------------------------
        for i in 1 to N_RANDOM loop
            uniform(s1, s2, r);
            value := natural(trunc(r * 65536.0)) mod 65536;
            uniform(s1, s2, r);
            if    r < 0.40 then op("push ", value);
            elsif r < 0.78 then op("pop  ");
            elsif r < 0.80 then op("load ", value mod 256);
            elsif r < 0.8002 then op("reset");
            else               op("idle ");
            end if;
        end loop;

        report "total: " & integer'image(checks) & " checks, " &
               integer'image(errors) & " errors";
        assert errors = 0 report "STACK TEST FAILED" severity failure;
        report "STACK TEST PASSED";
        done <= true;
        wait;
    end process;

    -- The control logic must never request two operations at once.
    exclusive : process(clock)
        variable n : natural;
    begin
        if rising_edge(clock) then
            n := 0;
            if reset   = '1' then n := n + 1; end if;
            if push    = '1' then n := n + 1; end if;
            if pop     = '1' then n := n + 1; end if;
            if load_sp = '1' then n := n + 1; end if;
            assert n <= 1 report "more than one stack operation requested" severity error;
        end if;
    end process;

end architecture;
