#ifndef _HEISHA_KNX_RULES_H_
#define _HEISHA_KNX_RULES_H_

// The hot water one-shot ruleset that the KNX page can add to /rules.txt.
// It is a copy of Examples/Rules/KNX-DHW-One-Shot/rules.txt (documented and
// tested there); tests/knx/run_tests.py fails when the two differ.

static const char knxDhwOneShotMarker[] PROGMEM = "on knx#DHWOneShot then";

static const char knxDhwOneShotRules[] PROGMEM = R"====(
on knxdhw_mode then
   #knxDhwCur = @Operating_Mode_State;
   if #knxDhwCur == 7 then
      #knxDhwCur = 2;
   end
   if #knxDhwCur == 8 then
      #knxDhwCur = 6;
   end
end

on knxdhw_step then
   knxdhw_mode();
   if #knxDhw == 1 then
      if #knxDhwCap == 0 then
         #knxDhwCap = 1;
         #knxDhwMode = #knxDhwCur;
         #knxDhwWant = #knxDhwCur;
         #knxDhwOff = 0;
         if @Heatpump_State == 0 then
            #knxDhwOff = 1;
            #knxDhwWant = 3;
         elseif #knxDhwCur < 3 then
            #knxDhwWant = #knxDhwCur + 4;
         end
      end
      #knxDhwTry = #knxDhwTry + 1;
      if #knxDhwTry > 6 then
         #knxDhw = 4;
         #knxDhwTry = 0;
         setTimer(40, 30);
      elseif #knxDhwCur != #knxDhwWant then
         @SetOperationMode = #knxDhwWant;
         setTimer(40, 30);
      elseif @Heatpump_State == 0 then
         @SetHeatpump = 1;
         setTimer(40, 30);
      else
         #knxDhw = 2;
         #knxDhwTry = 0;
         @SetForceDHW = 1;
         setTimer(40, 30);
      end
   elseif #knxDhw == 2 then
      if @Force_DHW_State == 1 then
         #knxDhw = 3;
         #knxDhwTry = 0;
         setTimer(40, 60);
      else
         #knxDhwTry = #knxDhwTry + 1;
         if #knxDhwTry > 4 then
            #knxDhw = 4;
            #knxDhwTry = 0;
            setTimer(40, 30);
         else
            @SetForceDHW = 1;
            setTimer(40, 30);
         end
      end
   elseif #knxDhw == 3 then
      if @Force_DHW_State == 0 then
         #knxDhw = 4;
         #knxDhwTry = 0;
         setTimer(40, 30);
      else
         #knxDhwTry = #knxDhwTry + 1;
         if #knxDhwTry > 240 then
            #knxDhw = 4;
            #knxDhwTry = 0;
            @SetForceDHW = 0;
            setTimer(40, 30);
         else
            setTimer(40, 60);
         end
      end
   elseif #knxDhw == 4 then
      #knxDhwTry = #knxDhwTry + 1;
      #knxDhwAct = 0;
      if #knxDhwCur != #knxDhwMode then
         #knxDhwAct = 2;
      end
      if #knxDhwOff == 1 then
         if @Heatpump_State == 1 then
            #knxDhwAct = 1;
         end
      end
      if #knxDhwTry > 6 then
         #knxDhwAct = 0;
      end
      if #knxDhwAct == 1 then
         @SetHeatpump = 0;
         setTimer(40, 30);
      elseif #knxDhwAct == 2 then
         @SetOperationMode = #knxDhwMode;
         setTimer(40, 30);
      else
         #knxDhw = 0;
      end
   end
end

on knx#DHWOneShot then
   if isset(#knxDhw) == 0 then
      #knxDhw = 0;
   end
   if knx#DHWOneShot == 1 then
      if #knxDhw == 0 then
         #knxDhw = 1;
         #knxDhwCap = 0;
         #knxDhwTry = 0;
         knxdhw_step();
      end
   else
      if #knxDhw == 2 then
         @SetForceDHW = 0;
      end
      if #knxDhw == 3 then
         @SetForceDHW = 0;
      end
      if #knxDhw > 0 then
         if #knxDhw < 4 then
            #knxDhw = 4;
            #knxDhwTry = 0;
            setTimer(40, 30);
         end
      end
   end
end

on timer=40 then
   knxdhw_step();
end

on @Force_DHW_State then
   if isset(#knxDhw) then
      if #knxDhw == 2 then
         knxdhw_step();
      elseif #knxDhw == 3 then
         knxdhw_step();
      end
   end
end
)====";

#endif
