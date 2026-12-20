--------------------------------------------------------------------------------------------------
--
-- Testbench for stack_engine.vhd
--
-- A reference model (T, N, I and two 256-cell stacks, written as plain variables) is run
-- alongside the stack engine.  After every clock edge, T, N, I, J/K and i_zero are compared
-- with the model, and so are the two stack outputs whenever the model knows what the top
-- of that stack holds.
--
-- Part 1 runs directed sequences built from real NC4000 instructions:
--   DUP, DROP, SWAP, OVER, a memory fetch, D2*, >R, R>, R@-style reads, the T/I swap
--   (DFC1), CALL and return, a NEXT loop that counts I down to zero and pops, and J/K.
--
-- Part 2 applies random legal control combinations with random data on the inputs.
-- "Legal" means what the decoder must guarantee:
--   - at most one source for N and at most one for I (none = hold);
--   - never push and pop the same stack together;
--   - a data-stack pop always loads N from the stack, a return-stack pop always loads I
--     from the stack;
--   - load_jk only on its own (no stack operations in the same cycle).
--
-- A monitor process reports any illegal combination, so the same checks can be reused
-- later when the decoder drives this module.
--
-- Run with GHDL (VHDL-2008):
--     ghdl -a --std=08 ../rtl/stack.vhd ../rtl/stack_engine.vhd stack_engine_tb.vhd
--     ghdl -r --std=08 stack_engine_tb
--
--------------------------------------------------------------------------------------------------

library ieee;
use ieee.std_logic_1164.all;
use ieee.numeric_std.all;
use ieee.math_real.all;

entity stack_engine_tb is
end entity;

architecture sim of stack_engine_tb is

    constant PERIOD   : time    := 10 ns;
    constant N_RANDOM : natural := 200000;

    signal clock        : std_logic := '0';
    signal reset        : std_logic := '0';

    signal shifter_in   : std_logic_vector(31 downto 0) := (others => '0');
    signal data_in      : std_logic_vector(15 downto 0) := (others => '0');
    signal pc_plus1_c   : std_logic_vector(15 downto 0) := (others => '0');

    signal t, n, i, jk  : std_logic_vector(15 downto 0);
    signal i_zero       : std_logic;
    signal ds_out       : std_logic_vector(15 downto 0);
    signal rs_out       : std_logic_vector(15 downto 0);

    signal load_jk      : std_logic := '0';
    signal load_t       : std_logic := '0';
    signal n_from_t     : std_logic := '0';
    signal n_from_data  : std_logic := '0';
    signal n_from_shift : std_logic := '0';
    signal n_from_stack : std_logic := '0';
    signal i_from_t     : std_logic := '0';
    signal i_from_stack : std_logic := '0';
    signal i_dec        : std_logic := '0';
    signal i_call       : std_logic := '0';
    signal push_rs      : std_logic := '0';
    signal pop_rs       : std_logic := '0';
    signal push_ds      : std_logic := '0';
    signal pop_ds       : std_logic := '0';

    signal done : boolean := false;

    -- Control word for one cycle, as a string of signal names, for example
    -- "load_t n_from_t push_ds".  Kept as text so the directed tests read like
    -- the instruction tables.
    subtype name_t is string(1 to 80);

    function pad(s : string) return name_t is
        variable r : name_t := (others => ' ');
    begin
        r(1 to s'length) := s;
        return r;
    end function;

begin

    dut : entity work.stack_engine
        port map (
            clock        => clock,
            reset        => reset,
            shifter_in   => shifter_in,
            data_in      => data_in,
            pc_plus1_c   => pc_plus1_c,
            t            => t,
            n            => n,
            i            => i,
            jk           => jk,
            i_zero       => i_zero,
            ds_out       => ds_out,
            rs_out       => rs_out,
            load_jk      => load_jk,
            load_t       => load_t,
            n_from_t     => n_from_t,
            n_from_data  => n_from_data,
            n_from_shift => n_from_shift,
            n_from_stack => n_from_stack,
            i_from_t     => i_from_t,
            i_from_stack => i_from_stack,
            i_dec        => i_dec,
            i_call       => i_call,
            push_rs      => push_rs,
            pop_rs       => pop_rs,
            push_ds      => push_ds,
            pop_ds       => pop_ds
        );

    clock <= not clock after PERIOD / 2 when not done;

    stimulus : process

        type mem_t   is array(0 to 255) of std_logic_vector(15 downto 0);
        type valid_t is array(0 to 255) of boolean;

        -- reference model
        variable mt, mn, mi       : std_logic_vector(15 downto 0) := (others => '0');
        variable dmem, rmem       : mem_t;
        variable dvalid, rvalid   : valid_t := (others => false);
        variable dsp, rsp         : natural range 0 to 255 := 255;

        variable errors, checks   : natural := 0;
        variable s1, s2           : positive := 7;
        variable r                : real;

        impure function rnd(limit : natural) return natural is
        begin
            uniform(s1, s2, r);
            return natural(trunc(r * real(limit))) mod limit;
        end function;

        impure function rnd16 return std_logic_vector is
        begin
            return std_logic_vector(to_unsigned(rnd(65536), 16));
        end function;

        function has(ctl : name_t; word : string) return boolean is
            variable w : string(1 to word'length + 2);
        begin
            w := ' ' & word & ' ';
            for k in 1 to ctl'length - w'length + 1 loop
                if (k = 1 and ctl(1 to word'length + 1) = word & ' ') or
                   (k > 1 and ctl(k to k + w'length - 1) = w) then
                    return true;
                end if;
            end loop;
            return false;
        end function;

        procedure check(name : string; got, expect : std_logic_vector; ctl : name_t) is
        begin
            checks := checks + 1;
            if got /= expect then
                errors := errors + 1;
                report name & " = " & to_hstring(got) & ", expected " & to_hstring(expect) &
                       "  after: " & ctl severity error;
            end if;
        end procedure;

        -- One clock cycle: drive the controls named in ctl, update the model, check.
        procedure cycle(ctl : name_t) is
            variable nt, nn, ni : std_logic_vector(15 downto 0);
            variable ndsp, nrsp : natural range 0 to 255;
            variable zexp       : std_logic_vector(0 downto 0);
        begin
            reset        <= '1' when has(ctl, "reset")        else '0';
            load_jk      <= '1' when has(ctl, "load_jk")      else '0';
            load_t       <= '1' when has(ctl, "load_t")       else '0';
            n_from_t     <= '1' when has(ctl, "n_from_t")     else '0';
            n_from_data  <= '1' when has(ctl, "n_from_data")  else '0';
            n_from_shift <= '1' when has(ctl, "n_from_shift") else '0';
            n_from_stack <= '1' when has(ctl, "n_from_stack") else '0';
            i_from_t     <= '1' when has(ctl, "i_from_t")     else '0';
            i_from_stack <= '1' when has(ctl, "i_from_stack") else '0';
            i_dec        <= '1' when has(ctl, "i_dec")        else '0';
            i_call       <= '1' when has(ctl, "i_call")       else '0';
            push_rs      <= '1' when has(ctl, "push_rs")      else '0';
            pop_rs       <= '1' when has(ctl, "pop_rs")       else '0';
            push_ds      <= '1' when has(ctl, "push_ds")      else '0';
            pop_ds       <= '1' when has(ctl, "pop_ds")       else '0';
            wait until rising_edge(clock);

            -- model: everything below uses the values from before the edge
            nt := mt; nn := mn; ni := mi; ndsp := dsp; nrsp := rsp;
            if has(ctl, "reset") then
                nt := x"0000"; nn := x"0000"; ni := x"0000"; ndsp := 255; nrsp := 255;
                dvalid := (others => false); rvalid := (others => false);
            else
                if has(ctl, "load_t")       then nt := shifter_in(15 downto 0); end if;
                if has(ctl, "n_from_t")     then nn := mt; end if;
                if has(ctl, "n_from_data")  then nn := data_in; end if;
                if has(ctl, "n_from_shift") then nn := shifter_in(31 downto 16); end if;
                if has(ctl, "n_from_stack") then nn := dmem(dsp); end if;
                if has(ctl, "i_from_t")     then ni := mt; end if;
                if has(ctl, "i_from_stack") then ni := rmem(rsp); end if;
                if has(ctl, "i_dec")        then ni := std_logic_vector(unsigned(mi) - 1); end if;
                if has(ctl, "i_call")       then ni := pc_plus1_c; end if;
                if has(ctl, "push_ds") then
                    ndsp := (dsp + 1) mod 256; dmem(ndsp) := mn; dvalid(ndsp) := true;
                end if;
                if has(ctl, "pop_ds")  then ndsp := (dsp + 255) mod 256; end if;
                if has(ctl, "push_rs") then
                    nrsp := (rsp + 1) mod 256; rmem(nrsp) := mi; rvalid(nrsp) := true;
                end if;
                if has(ctl, "pop_rs")  then nrsp := (rsp + 255) mod 256; end if;
                if has(ctl, "load_jk") then
                    ndsp := to_integer(unsigned(mt(7 downto 0)));
                    nrsp := to_integer(unsigned(mt(15 downto 8)));
                end if;
            end if;
            mt := nt; mn := nn; mi := ni; dsp := ndsp; rsp := nrsp;

            wait for 1 ns;
            check("T", t, mt, ctl);
            check("N", n, mn, ctl);
            check("I", i, mi, ctl);
            check("JK", jk, std_logic_vector(to_unsigned(rsp, 8)) & std_logic_vector(to_unsigned(dsp, 8)), ctl);
            if mi = x"0000" then zexp := "1"; else zexp := "0"; end if;
            check("i_zero", (0 => i_zero), zexp, ctl);
            if dvalid(dsp) then check("ds_out", ds_out, dmem(dsp), ctl); end if;
            if rvalid(rsp) then check("rs_out", rs_out, rmem(rsp), ctl); end if;

            -- fresh random data on the inputs for the next cycle
            shifter_in <= rnd16 & rnd16;
            data_in    <= rnd16;
            pc_plus1_c <= rnd16;
        end procedure;

        procedure c(s : string) is begin cycle(pad(s)); end procedure;

        -- Random legal control word.
        impure function random_ctl return name_t is
            variable s       : string(1 to 80) := (others => ' ');
            variable p       : natural := 1;
            variable ds, rs  : natural;           -- 0 none, 1 push, 2 pop
            procedure add(w : string) is
            begin
                s(p to p + w'length - 1) := w;
                p := p + w'length + 1;
            end procedure;
        begin
            if rnd(5000) = 0 then add("reset"); return s; end if;
            if rnd(200) = 0  then add("load_jk"); return s; end if;
            if rnd(2) = 0 then add("load_t"); end if;
            ds := rnd(3); rs := rnd(3);
            if ds = 2 then
                add("pop_ds"); add("n_from_stack");
            else
                if ds = 1 then add("push_ds"); end if;
                case rnd(5) is
                    when 0 => add("n_from_t");
                    when 1 => add("n_from_data");
                    when 2 => add("n_from_shift");
                    when others => null;
                end case;
            end if;
            if rs = 2 then
                add("pop_rs"); add("i_from_stack");
            else
                if rs = 1 then add("push_rs"); end if;
                case rnd(6) is
                    when 0 => add("i_from_t");
                    when 1 => add("i_dec");
                    when 2 => add("i_call");
                    when others => null;
                end case;
            end if;
            return s;
        end function;

    begin
        wait until rising_edge(clock);

        -- Part 1: directed sequences -----------------------------------------------------
        c("reset");
        -- put 1111 in T via the shifter, then build a small stack with DUP-like pushes
        shifter_in <= x"0000_1111"; c("load_t");
        shifter_in <= x"0000_2222"; c("load_t n_from_t push_ds");      -- 2222 / 1111
        shifter_in <= x"0000_3333"; c("load_t n_from_t push_ds");      -- 3333 / 2222 / 1111
        shifter_in <= x"0000_3333"; c("load_t n_from_t push_ds");      -- DUP: 3333 3333 2222 1111
        c("load_t n_from_stack pop_ds");                                -- DROP
        c("load_t n_from_t");                                           -- SWAP (T from shifter)
        c("n_from_t push_ds load_t");                                   -- OVER
        data_in <= x"ABCD"; c("n_from_data push_ds");                   -- nn @, cycle 1
        c("load_t n_from_t");                                           -- nn @, cycle 2
        c("load_t n_from_shift");                                       -- D2* style
        c("load_t n_from_stack pop_ds i_from_t push_rs");               -- >R
        c("load_t n_from_t push_ds i_from_stack pop_rs");               -- R>
        c("load_t i_from_t");                                           -- DFC1: swap T and I
        c("i_call push_rs");                                            -- CALL
        c("i_call push_rs");                                            -- nested CALL
        c("i_from_stack pop_rs");                                       -- return
        c("load_t n_from_t i_from_stack pop_rs");                       -- ALU op with return bit
        -- NEXT loop: I = 3, count down to 0, then pop
        shifter_in <= x"0000_0003"; c("load_t");
        c("load_t n_from_stack pop_ds i_from_t push_rs");               -- 3 FOR (>R)
        for k in 1 to 3 loop
            c("i_dec");                                                 -- NEXT while I /= 0
        end loop;
        assert i_zero = '1' report "i_zero not set at the end of the loop" severity error;
        c("i_from_stack pop_rs");                                       -- NEXT at I = 0: pop
        -- J/K: write both pointers from T, then use the stacks at the new place
        shifter_in <= x"0000_4080"; c("load_t");
        c("load_jk");
        c("load_t n_from_t push_ds i_from_t push_rs");
        c("load_t n_from_stack pop_ds i_from_stack pop_rs");
        -- wrap both stacks right round
        for k in 0 to 259 loop c("load_t n_from_t push_ds i_call push_rs"); end loop;
        for k in 0 to 259 loop c("load_t n_from_stack pop_ds i_from_stack pop_rs"); end loop;

        report "directed tests: " & integer'image(checks) & " checks, " &
               integer'image(errors) & " errors";

        -- Part 2: random legal control words ----------------------------------------------
        for k in 1 to N_RANDOM loop
            cycle(random_ctl);
        end loop;

        report "total: " & integer'image(checks) & " checks, " & integer'image(errors) & " errors";
        assert errors = 0 report "STACK ENGINE TEST FAILED" severity failure;
        report "STACK ENGINE TEST PASSED";
        done <= true;
        wait;
    end process;

    -- Rules the decoder must keep.  Reused later when the decoder drives the engine.
    monitor : process(clock)
        function count(a, b, c2, d : std_logic) return natural is
            variable k : natural := 0;
        begin
            if a = '1' then k := k + 1; end if;
            if b = '1' then k := k + 1; end if;
            if c2 = '1' then k := k + 1; end if;
            if d = '1' then k := k + 1; end if;
            return k;
        end function;
    begin
        if rising_edge(clock) and reset = '0' then
            assert count(n_from_t, n_from_data, n_from_shift, n_from_stack) <= 1
                report "more than one source for N" severity error;
            assert count(i_from_t, i_from_stack, i_dec, i_call) <= 1
                report "more than one source for I" severity error;
            assert not (push_ds = '1' and pop_ds = '1')
                report "data stack push and pop together" severity error;
            assert not (push_rs = '1' and pop_rs = '1')
                report "return stack push and pop together" severity error;
            assert pop_ds = '0' or n_from_stack = '1'
                report "data stack pop without n_from_stack" severity error;
            assert pop_rs = '0' or i_from_stack = '1'
                report "return stack pop without i_from_stack" severity error;
            assert load_jk = '0' or (push_ds = '0' and pop_ds = '0' and push_rs = '0' and pop_rs = '0')
                report "load_jk together with a stack operation" severity error;
        end if;
    end process;

end architecture;
