# x86_64 Linux SysV C-export entry registers; does not alter message arguments.
set pagination off
set confirm off
set breakpoint pending on
set auto-load off
handle SIGPWR nostop noprint pass
handle SIGXCPU nostop noprint pass
handle SIG34 SIG35 SIG36 SIG37 SIG38 nostop noprint pass
# Let Unity/Mono's own handlers receive SIGSEGV. A fatal signal still prevents
# the completion marker and manifest; this is not crash suppression.
handle SIGSEGV nostop noprint pass
set logging file capture.log
set logging overwrite off
set logging enabled on
init-if-undefined $oni_detach_when_complete = 1
init-if-undefined $oni_capture_first_frame = 0
set $oni_session = 0
set $oni_sequence = 0
set $oni_elements = 0
set $oni_diseases = 0
set $oni_failed = 0
set $oni_complete = 0
set $oni_tables_complete = 0
set $oni_cells = 0
set $oni_start = 0
set $oni_frame = 0

define oni_stop_failed_capture
  if $oni_failed && $oni_detach_when_complete
    printf "ONI_CAPTURE_STOPPED incomplete inputs; resuming game\n"
    detach
    quit 2
  end
end

define oni_capture_table
  if $oni_capture_first_frame && !$oni_complete
    if ($oni_id == 1108437482 && $oni_elements) || ($oni_id == 825301935 && $oni_diseases)
      printf "ONI_UNSUPPORTED repeated-table sequence=%d id=%u\n", $oni_sequence, $oni_id
    end
  end
  if !$oni_complete && ($oni_id == 1108437482 || $oni_id == 825301935)
    if $oni_session != 1 || $oni_length < 4 || $oni_length > 67108864 || $oni_payload == 0 || $oni_count != 1
      set $oni_failed = 1
      printf "ONI_SETUP_REJECTED session=%d id=%u length=%d count=%d\n", $oni_session, $oni_id, $oni_length, $oni_count
    else
      if $oni_id == 1108437482 && !$oni_elements
        info symbol $pc
        dump binary memory elements.bin $oni_payload ($oni_payload + $oni_length)
        set $oni_elements = 1
        printf "ONI_ELEMENTS bytes=%d sequence=%d\n", $oni_length, $oni_sequence
      end
      if $oni_id == 825301935 && !$oni_diseases
        info symbol $pc
        dump binary memory diseases.bin $oni_payload ($oni_payload + $oni_length)
        set $oni_diseases = 1
        printf "ONI_DISEASES bytes=%d sequence=%d\n", $oni_length, $oni_sequence
      end
      if $oni_elements && $oni_diseases && !$oni_failed && !$oni_tables_complete
        set $oni_tables_complete = 1
        printf "ONI_SETUP_COMPLETE session=1\n"
        if !$oni_capture_first_frame
          set $oni_complete = 1
          info sharedlibrary
          if $oni_detach_when_complete
            detach
            quit 0
          end
        end
      end
    end
  end
end

define oni_capture_frame_input
  if $oni_capture_first_frame && !$oni_complete && !$oni_failed
    if $oni_id == 2062421945 || $oni_id == 3363520610 || $oni_id == 3519640899 || $oni_id == 1078620451
      if $oni_session != 1 || !$oni_tables_complete || $oni_count != 1 || $oni_length <= 0 || $oni_length > 67108864 || $oni_payload == 0
        set $oni_failed = 1
      else
        if $oni_id == 2062421945
          if $oni_cells || $oni_start || $oni_length < 14
            set $oni_failed = 1
          else
            info symbol $pc
            dump binary memory cells.bin $oni_payload ($oni_payload + $oni_length)
            set $oni_cells = 1
            printf "ONI_CELLS bytes=%d sequence=%d\n", $oni_length, $oni_sequence
          end
        end
        if $oni_id == 3363520610
          if !$oni_cells || $oni_start || $oni_length != 4
            set $oni_failed = 1
          else
            dump binary memory start.bin $oni_payload ($oni_payload + $oni_length)
            set $oni_start = 1
            printf "ONI_START bytes=%d sequence=%d\n", $oni_length, $oni_sequence
          end
        end
        if $oni_id == 3519640899
          if !$oni_start || $oni_frame
            set $oni_failed = 1
          else
            dump binary memory frame.bin $oni_payload ($oni_payload + $oni_length)
            set $oni_frame = 1
            printf "ONI_FRAME bytes=%d sequence=%d\n", $oni_length, $oni_sequence
          end
        end
        if $oni_id == 1078620451
          if !$oni_frame
            set $oni_failed = 1
          else
            dump binary memory visibility.bin $oni_payload ($oni_payload + $oni_length)
            printf "ONI_VISIBILITY bytes=%d sequence=%d\n", $oni_length, $oni_sequence
            set $oni_complete = 1
            printf "ONI_FIRST_FRAME_COMPLETE session=1\n"
            info sharedlibrary
            if $oni_detach_when_complete
              detach
              quit 0
            end
          end
        end
      end
      if $oni_failed
        printf "ONI_SETUP_REJECTED frame input order or arguments\n"
      end
    else
      if $oni_id != 1108437482 && $oni_id != 825301935
        printf "ONI_UNSUPPORTED sequence=%d id=%u\n", $oni_sequence, $oni_id
      end
    end
  end
end

break SIM_Initialize
commands
  silent
  set $oni_session = $oni_session + 1
  if $oni_session != 1 && !$oni_complete
    set $oni_failed = 1
    printf "ONI_SETUP_REJECTED repeated initialization\n"
  end
  printf "ONI_INITIALIZE session=%d\n", $oni_session
  oni_stop_failed_capture
  continue
end

break SIM_HandleMessage
commands
  silent
  set $oni_sequence = $oni_sequence + 1
  set $oni_id = (unsigned int)$rdi
  set $oni_length = (int)$rsi
  set $oni_count = 1
  set $oni_payload = (unsigned char*)$rdx
  printf "ONI_MESSAGE sequence=%d id=%u length=%d count=1\n", $oni_sequence, $oni_id, $oni_length
  oni_capture_table
  oni_capture_frame_input
  oni_stop_failed_capture
  continue
end

break SIM_HandleMessages
commands
  silent
  set $oni_sequence = $oni_sequence + 1
  set $oni_id = (unsigned int)$rdi
  set $oni_length = (int)$rsi
  set $oni_count = (int)$rdx
  set $oni_payload = (unsigned char*)$rcx
  printf "ONI_BATCH sequence=%d id=%u length=%d count=%d\n", $oni_sequence, $oni_id, $oni_length, $oni_count
  oni_capture_table
  oni_capture_frame_input
  oni_stop_failed_capture
  continue
end
