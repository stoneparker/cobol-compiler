      *> Programa simples para validar o compilador (todas as etapas).
       IDENTIFICATION DIVISION.
       PROGRAM-ID. VALIDACAO.
       DATA DIVISION.
       WORKING-STORAGE SECTION.
       01 WS-NOME        PIC X(10)    VALUE SPACES.
       01 WS-NUM1        PIC 9(3)     VALUE ZEROS.
       01 WS-NUM2        PIC 9(3)     VALUE ZEROS.
       01 WS-SOMA        PIC 9(4)     VALUE ZEROS.
       01 WS-MEDIA       PIC 9(3)V99  VALUE ZEROS.
       01 WS-MEDIA-ED    PIC ZZ9.99.
       01 WS-I           PIC 9        VALUE ZEROS.
       PROCEDURE DIVISION.
       INICIO.
           DISPLAY "DIGITE SEU NOME: " WITH NO ADVANCING
           ACCEPT WS-NOME
           DISPLAY "DIGITE O PRIMEIRO NUMERO: " WITH NO ADVANCING
           ACCEPT WS-NUM1
           DISPLAY "DIGITE O SEGUNDO NUMERO: " WITH NO ADVANCING
           ACCEPT WS-NUM2

           ADD WS-NUM1 WS-NUM2 GIVING WS-SOMA
           COMPUTE WS-MEDIA = WS-SOMA / 2
           MOVE WS-MEDIA TO WS-MEDIA-ED

           DISPLAY "OLA, " WS-NOME
           DISPLAY "SOMA:  " WS-SOMA
           DISPLAY "MEDIA: " WS-MEDIA-ED

           IF WS-SOMA > 100
               DISPLAY "SOMA MAIOR QUE 100"
           ELSE
               DISPLAY "SOMA ATE 100"
           END-IF

           PERFORM CONTAR
           STOP RUN.

       CONTAR.
           PERFORM VARYING WS-I FROM 1 BY 1 UNTIL WS-I > 3
               DISPLAY "CONTAGEM " WS-I
           END-PERFORM.
