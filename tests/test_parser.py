from pathlib import Path
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[1]
PARSER = ROOT / "build" / "cobol"
ID = "IDENTIFICATION DIVISION.\nPROGRAM-ID. EXEMPLO.\n"
PROCEDURE = "PROCEDURE DIVISION.\n"
DATA = "DATA DIVISION.\nWORKING-STORAGE SECTION.\n"


# O compilador grava o C e o executavel no diretorio atual: os testes
# rodam num diretorio temporario para nao deixar arquivos no repositorio.
SAIDA = tempfile.TemporaryDirectory()


def parse(source):
    fixed = "".join(f"       {line}\n" for line in source.splitlines())
    return subprocess.run([PARSER, "-C"], input=fixed, text=True, capture_output=True,
                          timeout=10, check=False, cwd=SAIDA.name)


def fixo(source):
    """Coloca cada linha na Area A (coluna 8) do formato fixo."""
    return "".join(f"       {line}\n" for line in source.splitlines())


def compilar_e_executar(source, entrada="", extras=None):
    """Compila o fonte (formato fixo) e executa o programa gerado.
    extras: outros arquivos (copybooks, subprogramas) na pasta do fonte."""
    pasta = Path(tempfile.mkdtemp(dir=SAIDA.name))
    fonte = pasta / "prog.cob"
    fonte.write_text(fixo(source))
    for nome, conteudo in (extras or {}).items():
        (pasta / nome).write_text(fixo(conteudo))
    compilacao = subprocess.run([PARSER, "-q", "prog.cob"], text=True, capture_output=True,
                                timeout=60, check=False, cwd=pasta)
    if compilacao.returncode != 0:
        return compilacao, None, pasta
    execucao = subprocess.run([pasta / "saida" / "prog"], input=entrada, text=True, capture_output=True,
                              timeout=10, check=False, cwd=pasta)
    return compilacao, execucao, pasta


class SintaxeTest(unittest.TestCase):
    def test_divisoes_obrigatorias(self):
        result = parse(ID.lower() + PROCEDURE.lower() + "    stop run.")
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_divisoes_e_sentencas(self):
        result = parse(ID + """ENVIRONMENT DIVISION.
CONFIGURATION SECTION.
SOURCE-COMPUTER. MAQUINA.
OBJECT-COMPUTER. MAQUINA.
INPUT-OUTPUT SECTION.
FILE-CONTROL.
    SELECT PESSOAS ASSIGN TO "pessoas.dat"
      ORGANIZATION IS LINE SEQUENTIAL.
DATA DIVISION.
FILE SECTION.
FD PESSOAS.
01 PESSOA.
   05 NOME PIC X(15) VALUE SPACES.
WORKING-STORAGE SECTION.
77 CONTADOR PIC 9(3) VALUE ZERO.
88 VAZIO VALUE 0.
PROCEDURE DIVISION.
PRINCIPAL SECTION.
INICIO.
    OPEN OUTPUT PESSOAS
    ACCEPT NOME OF PESSOA
    IF CONTADOR = 0
       MOVE "ANA" TO NOME OF PESSOA
    ELSE
       DISPLAY NOME OF PESSOA
    END-IF
    PERFORM GRAVAR
    GO TO FIM.
GRAVAR.
    WRITE PESSOA
    CLOSE PESSOAS.
FIM.
    STOP RUN.
END PROGRAM EXEMPLO.
""")
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_resultado_das_divisoes(self):
        result = parse(ID + DATA + """01 CLIENTE.
   05 NOME PIC X(10) VALUE SPACES.
77 CONTADOR PIC 9 VALUE 0.
   88 VAZIO VALUE 0.
""" + PROCEDURE + """INICIO.
    MOVE "ANA" TO NOME OF CLIENTE
    STOP RUN.
""")
        self.assertEqual(result.returncode, 0, result.stderr)
        for linha in ("IDENTIFICATION DIVISION (linha 1)",
                      "  PROGRAM-ID: EXEMPLO",
                      "DATA DIVISION (linha 3)",
                      "  WORKING-STORAGE SECTION",
                      "    [grupo] 01 CLIENTE",
                      "      05 NOME PIC X(10) VALUE SPACES",
                      "      88 VAZIO VALUE 0",
                      "PROCEDURE DIVISION (linha 9)",
                      "  PARAGRAFO INICIO (linha 10)",
                      '    [11] MOVE "ANA" TO NOME OF CLIENTE',
                      "    [12] STOP RUN",
                      "Analise sintatica concluida sem erros."):
            self.assertIn(linha + "\n", result.stdout)
        self.assertNotIn("ENVIRONMENT DIVISION", result.stdout)

    def test_sem_resultado_em_erro(self):
        result = parse(ID + PROCEDURE + "    STOP RUN")
        self.assertEqual(result.returncode, 1)
        self.assertIn("=== SEPARACAO DE COLUNAS", result.stdout)
        self.assertNotIn("DIVISION (linha", result.stdout)
        self.assertNotIn("concluida sem erros", result.stdout)

    def test_regras_flexibilizadas_geram_aviso(self):
        # Fontes da disciplina recuam 01/77 para a Area B e omitem VALUE.
        source = ID + DATA + "    77 CONTADOR PIC 9.\n    01 GRUPO.\n" \
                 "       05 ITEM PIC X VALUE SPACE.\n" + PROCEDURE + "    STOP RUN."
        result = parse(source)
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn(":5:12: aviso: nivel '77' fora da Area A", result.stderr)
        self.assertIn(":6:12: aviso: nivel '01' fora da Area A", result.stderr)
        # VALUE ausente e verificado pela analise semantica (informativo).
        self.assertIn("[I] Info semantica em <stdin>, linha 5, coluna 12: item 'CONTADOR' sem VALUE",
                      result.stderr)
        self.assertNotIn("erro", result.stderr.lower())

    def test_construcoes_comuns(self):
        result = parse(ID + """ENVIRONMENT DIVISION.
CONFIGURATION SECTION.
SPECIAL-NAMES.
    DECIMAL-POINT IS COMMA.
INPUT-OUTPUT SECTION.
FILE-CONTROL.
    SELECT CLIENTES ASSIGN TO "clientes.dat"
      ORGANIZATION IS INDEXED ACCESS MODE IS DYNAMIC
      RECORD KEY IS CODIGO
      ALTERNATE RECORD KEY IS EMAIL WITH DUPLICATES
      FILE STATUS IS FS.
DATA DIVISION.
FILE SECTION.
FD CLIENTES
    LABEL RECORD IS STANDARD
    RECORD CONTAINS 40 CHARACTERS.
01 CLIENTE.
   05 CODIGO PIC 9(4).
   05 EMAIL PIC X(36).
WORKING-STORAGE SECTION.
01 FS PIC XX VALUE SPACES.
01 TAXA PIC 9(3)V99 VALUE 5,37.
01 SAIDA PIC -ZZZ.ZZ9,99 VALUE ZERO.
01 TABELA.
   05 ITEM OCCURS 5 TIMES ASCENDING KEY IS CHAVE INDEXED BY IDX.
      10 CHAVE PIC 9 VALUE 0.
01 IND PIC 9 VALUE 1.
PROCEDURE DIVISION.
INICIO.
    ADD 1 1 GIVING IND
    ADD 1 TO IND
       ON SIZE ERROR DISPLAY "ESTOURO"
       NOT ON SIZE ERROR DISPLAY "OK"
    END-ADD
    COMPUTE TAXA = TAXA * 2 ON SIZE ERROR DISPLAY "ESTOURO"
    DISPLAY FS(1:1) FUNCTION UPPER-CASE(FS) WITH NO ADVANCING
    PERFORM VARYING IND FROM 1 BY 1 UNTIL IND > 5
       IF CHAVE(IND) = 0
          CONTINUE
       ELSE
          DISPLAY CHAVE(IND)
    END-PERFORM
    INITIALIZE TABELA REPLACING NUMERIC BY ZEROS
    INSPECT FUNCTION REVERSE(FS) TALLYING IND FOR LEADING SPACES
    STOP RUN. *> fim
""")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("    01 SAIDA PIC -ZZZ.ZZ9,99 VALUE ZERO\n", result.stdout)

    def test_perform_inline_e_expressao(self):
        result = parse(ID + DATA + """01 CONTADOR PIC S9(5)V99 VALUE 0.
01 REPETICOES PIC 99 VALUE 2.
""" + PROCEDURE + """    PERFORM REPETICOES TIMES
       COMPUTE CONTADOR = (CONTADOR + 3) * 2
    END-PERFORM.
""")
        self.assertEqual(result.returncode, 0, result.stderr)

    def test_referencias_resolvidas_na_semantica(self):
        # A sintaxe aceita; a semantica (secao 4) rejeita os nomes.
        result = parse(ID + PROCEDURE + "    PERFORM DESTINO\n    MOVE X TO Y.")
        self.assertEqual(result.returncode, 1)
        self.assertIn("Analise sintatica concluida sem erros.", result.stdout)
        self.assertIn("PERFORM 'DESTINO': paragrafo ou secao nao declarado", result.stderr)
        self.assertIn("variavel 'X' nao declarada", result.stderr)

    def test_regras_semanticas(self):
        result = parse(ID + """ENVIRONMENT DIVISION.
INPUT-OUTPUT SECTION.
FILE-CONTROL.
    SELECT SAIDA ASSIGN TO "saida.dat".
DATA DIVISION.
FILE SECTION.
FD SAIDA.
01 LINHA PIC X(10).
WORKING-STORAGE SECTION.
01 CLIENTE.
   05 NOME PIC X(10) VALUE SPACES.
01 FORNECEDOR.
   05 NOME PIC X(10) VALUE SPACES.
01 LETRAS PIC A(3) VALUE "ABC".
01 NUMERO PIC 9(3) VALUE 0.
01 DUPLO PIC 9 VALUE 0.
01 DUPLO PIC 9 VALUE 0.
PROCEDURE DIVISION.
INICIO.
    OPEN OUTPUT SAIDA
    MOVE NOME OF CLIENTE TO LINHA
    WRITE LINHA
    CLOSE SAIDA
    MOVE LETRAS TO NUMERO
    MOVE 1 TO DUPLO
    MOVE LETRAS TO NUMERO OF CLIENTE
    DISPLAY NOME
    GO TO FIM
    OPEN INPUT ENTRADA.
FIM.
    STOP RUN.
""")
        self.assertEqual(result.returncode, 1)
        erros = [l for l in result.stderr.splitlines() if l.startswith("[E]")]
        esperado = [
            "linha 19, coluna 8: identificador 'DUPLO' duplicado no mesmo escopo",
            "linha 26, coluna 12: MOVE incompativel: dado alfabetico 'LETRAS'",
            "linha 27, coluna 22: referencia ambigua a 'DUPLO'",
            "linha 28, coluna 27: qualificacao de 'NUMERO' nao corresponde",
            "linha 29, coluna 20: referencia ambigua a 'NOME'",
            "linha 31, coluna 23: OPEN 'ENTRADA': arquivo nao declarado no FILE-CONTROL",
            "linha 31, coluna 23: OPEN 'ENTRADA': arquivo sem FD",
        ]
        self.assertEqual(len(erros), len(esperado), result.stderr)
        for erro, trecho in zip(erros, esperado):
            self.assertIn(trecho, erro)
        # WRITE usa o registro: deve ser associado ao arquivo do FD.
        self.assertNotIn("WRITE", result.stderr)

    def test_aritmetica_na_semantica(self):
        result = parse(ID + DATA + """01 A PIC 9(3) VALUE 0.
01 B PIC 9(3) VALUE 0.
01 NOME PIC X(5) VALUE SPACES.
01 SAIDA PIC ZZ9,99 VALUE ZERO.
01 GRUPO.
   05 CAMPO PIC 9 VALUE 0.
""" + PROCEDURE + """INICIO.
    ADD 1 TO A
    ADD A B GIVING SAIDA
    COMPUTE SAIDA ROUNDED = (A + B) / 2
    DIVIDE A BY 2 GIVING B REMAINDER CAMPO OF GRUPO
    ADD NOME TO A
    SUBTRACT 1 FROM SAIDA
    MULTIPLY 2 BY X
    COMPUTE B = A * FALTA + FUNCTION LENGTH(NOME)
    STOP RUN.
""")
        self.assertEqual(result.returncode, 1)
        erros = [l for l in result.stderr.splitlines() if l.startswith("[E]")]
        esperado = [
            "linha 17, coluna 16: ADD: operando 'NOME' nao e numerico (alfanumerico)",
            "linha 18, coluna 28: SUBTRACT: item 'SAIDA' que recebe o resultado nao e numerico "
            "(numerico editado)",
            "linha 19, coluna 26: variavel 'X' nao declarada",
            "linha 20, coluna 28: variavel 'FALTA' nao declarada",
        ]
        self.assertEqual(len(erros), len(esperado), result.stderr)
        for erro, trecho in zip(erros, esperado):
            self.assertIn(trecho, erro)
        # GRUPO foi usado como qualificador: nao e "nunca utilizado".
        self.assertNotIn("'GRUPO' declarado mas nunca utilizado", result.stderr)

    def test_programa_valido_sem_erros_semanticos(self):
        result = parse(ID + DATA + """01 OPCAO PIC X VALUE "S".
   88 SAIR VALUE "N".
01 TOTAL PIC 9(3) VALUE 0.
""" + PROCEDURE + """INICIO.
    IF SAIR OR TOTAL > 10 AND OPCAO IS ALPHABETIC
       PERFORM FIM
    END-IF
    IF OPCAO = "S" OR "s"
       ADD 1 TO TOTAL
    END-IF
    DISPLAY "TOTAL: " TOTAL.
FIM.
    STOP RUN.
""")
        self.assertEqual(result.returncode, 0, result.stderr)
        self.assertIn("=== ANALISE SEMANTICA: 0 erro(s)", result.stdout)

    def test_diagnosticos(self):
        cases = [
            ("", "IDENTIFICATION"),
            (ID, "PROCEDURE"),
            (ID + DATA + "ENVIRONMENT DIVISION.\n" + PROCEDURE, "nivel"),
            (ID.replace("PROGRAM-ID.", "PROGRAM-ID"), "esperado ."),
            (ID + DATA + "01 VAR PIC 9(0) VALUE 0.\n" + PROCEDURE, "repeticao"),
            (ID + DATA + "01 VAR PIC #.\n" + PROCEDURE, "figura PIC"),
            (ID + DATA + "01 GRUPO.\n01 OUTRO PIC 9.\n" + PROCEDURE, "PIC ou subcampo"),
            (ID + DATA + "88 FLAG.\n" + PROCEDURE, "VALUE"),
            (ID + PROCEDURE + "    MOVE 1 ITEM.", "TO"),
            (ID + PROCEDURE + "    DISPLAY.", "identificador"),
            (ID + PROCEDURE + "    IF X = 1 END-IF.", "instrucao"),
            (ID + PROCEDURE + "    STOP RUN", "fim do arquivo"),
            (ID + PROCEDURE + '    DISPLAY "OK"\nPARAGRAFO.\n    STOP RUN.',
             ":5:8: erro sintatico: esperado ."),
        ]
        for source, diagnostic in cases:
            with self.subTest(source=source):
                result = parse(source)
                self.assertEqual(result.returncode, 1)
                self.assertIn(diagnostic, result.stderr)

    def test_regressoes_lexicas(self):
        # Copias dos fontes de erro da primeira entrega. A figura PIC
        # -ZZZZZZZZZ9.99 do prog003 e valida e deixou de contar como erro.
        for source, count in (("prog002_erros.cob", 6), ("prog003_erros.cob", 10)):
            result = subprocess.run([PARSER, ROOT / "tests" / "regressao" / source], text=True,
                                    capture_output=True, timeout=5, check=False,
                                    cwd=SAIDA.name)
            self.assertEqual(result.returncode, 1)
            self.assertIn("=== TOKENS ===", result.stdout)
            self.assertIn(f"=== ANALISE SINTATICA ===\nNao executada: {count} erro(s) lexico(s)",
                          result.stdout)
            self.assertNotIn("DIVISION (linha", result.stdout)
            self.assertEqual(result.stderr.count("Erro lexico"), count)


class GeracaoTest(unittest.TestCase):
    """Secao 5: o programa gerado (C + GCC) executa com a semantica do COBOL."""

    def executar(self, source, entrada=""):
        compilacao, execucao, _ = compilar_e_executar(source, entrada)
        self.assertEqual(compilacao.returncode, 0, compilacao.stderr)
        self.assertEqual(execucao.returncode, 0, execucao.stderr)
        return execucao.stdout

    def test_display_move_e_edicao(self):
        saida = self.executar(ID + DATA + """01 NOME   PIC X(6) VALUE "ANA".
01 VALOR  PIC S9(3)V99 VALUE -12.5.
01 ED     PIC ZZ,ZZ9.99.
01 ED2    PIC $$$,$$9.99-.
""" + PROCEDURE + """    DISPLAY "[" NOME "] " VALOR.
    MOVE 1234.5 TO ED.
    MOVE VALOR TO ED2.
    DISPLAY "[" ED "][" ED2 "]".
    STOP RUN.""")
        self.assertEqual(saida, "[ANA   ] -012.50\n[ 1,234.50][    $12.50-]\n")

    def test_aritmetica(self):
        saida = self.executar(ID + DATA + """01 A PIC 9(3) VALUE 10.
01 B PIC 9(3) VALUE 3.
01 Q PIC 9(3).
01 R PIC 9(3).
01 M PIC 9(3)V9.
01 P PIC 99.
""" + PROCEDURE + """    DIVIDE A BY B GIVING Q REMAINDER R.
    COMPUTE M = (A + B) * 2 / 3.
    COMPUTE P ROUNDED = 10 / 4.
    ADD 1 2 TO A.
    MULTIPLY 100 BY A ON SIZE ERROR DISPLAY "ESTOURO".
    DISPLAY Q " " R " " M " " P " " A.
    STOP RUN.""")
        self.assertEqual(saida, "ESTOURO\n003 001 008.6 03 013\n")

    def test_controle_de_fluxo(self):
        saida = self.executar(ID + DATA + """01 I PIC 9 VALUE 0.
01 T PIC 9 VALUE 0.
01 FLAG PIC X VALUE "N".
   88 PRONTO VALUE "S" "Y".
""" + PROCEDURE + """INICIO.
    PERFORM ROTINA 3 TIMES.
    PERFORM VARYING I FROM 1 BY 1 UNTIL I > 3
        DISPLAY "I=" I WITH NO ADVANCING
    END-PERFORM.
    DISPLAY " ".
    PERFORM A THRU B.
    EVALUATE TRUE
        WHEN T = 1 DISPLAY "UM"
        WHEN T = 3 DISPLAY "TRES"
        WHEN OTHER DISPLAY "OUTRO"
    END-EVALUATE.
    MOVE "Y" TO FLAG.
    IF PRONTO AND NOT T > 5 DISPLAY "PRONTO".
    GO TO FIM.
ROTINA.
    ADD 1 TO T.
A.
    DISPLAY "A".
B.
    DISPLAY "B".
FIM.
    STOP RUN.""")
        self.assertEqual(saida, "I=1I=2I=3 \nA\nB\nTRES\nPRONTO\n")

    def test_strings(self):
        saida = self.executar(ID + DATA + """01 TXT PIC X(20) VALUE "ANA;BIA;CAIO".
01 P1  PIC X(5).
01 P2  PIC X(5).
01 P3  PIC X(5).
01 OUT PIC X(20).
01 N   PIC 99 VALUE 0.
""" + PROCEDURE + """    UNSTRING TXT DELIMITED BY ";" INTO P1 P2 P3.
    STRING P1 DELIMITED BY SPACE "-" P3 DELIMITED BY SIZE
        INTO OUT.
    INSPECT TXT TALLYING N FOR ALL "A".
    INSPECT OUT REPLACING ALL "A" BY "*".
    DISPLAY P2 "|" OUT "|" N "|"
        FUNCTION UPPER-CASE("abc").
    STOP RUN.""")
        self.assertEqual(saida, "BIA  |*N*-C*IO            |04|ABC\n")

    def test_tabela_e_search(self):
        saida = self.executar(ID + DATA + """01 TAB.
   05 ITEM OCCURS 3 TIMES INDEXED BY IX.
      10 CHAVE PIC X.
      10 VALOR PIC 99.
""" + PROCEDURE + """    MOVE "A10B20C30" TO TAB.
    SET IX TO 1.
    SEARCH ITEM AT END DISPLAY "NAO"
        WHEN CHAVE(IX) = "B" DISPLAY "B=" VALOR(IX).
    STOP RUN.""")
        self.assertEqual(saida, "B=20\n")

    def test_accept(self):
        saida = self.executar(ID + DATA + """01 NOME  PIC X(10).
01 IDADE PIC 9(3).
""" + PROCEDURE + """    ACCEPT NOME.
    ACCEPT IDADE.
    ADD 1 TO IDADE.
    DISPLAY NOME "/" IDADE.
    STOP RUN.""", "JOAO\n41\n")
        self.assertEqual(saida, "JOAO      /042\n")

    def test_arquivo_sequencial(self):
        source = ID + """ENVIRONMENT DIVISION.
INPUT-OUTPUT SECTION.
FILE-CONTROL.
    SELECT ARQ ASSIGN TO "dados.txt"
        ORGANIZATION IS LINE SEQUENTIAL.
DATA DIVISION.
FILE SECTION.
FD ARQ.
01 REG PIC X(10).
WORKING-STORAGE SECTION.
01 FIM-ARQ PIC X VALUE "N".
01 I PIC 9.
""" + PROCEDURE + """    OPEN OUTPUT ARQ.
    PERFORM VARYING I FROM 1 BY 1 UNTIL I > 2
        MOVE I TO REG
        WRITE REG
    END-PERFORM.
    CLOSE ARQ.
    OPEN INPUT ARQ.
    PERFORM UNTIL FIM-ARQ = "S"
        READ ARQ AT END MOVE "S" TO FIM-ARQ
            NOT AT END DISPLAY "LIDO " REG
        END-READ
    END-PERFORM.
    CLOSE ARQ.
    STOP RUN."""
        compilacao, execucao, pasta = compilar_e_executar(source)
        self.assertEqual(compilacao.returncode, 0, compilacao.stderr)
        self.assertEqual(execucao.stdout, "LIDO 1         \nLIDO 2         \n")
        self.assertEqual((pasta / "dados.txt").read_text(), "1\n2\n")

    def test_erro_impede_executavel(self):
        compilacao, execucao, pasta = compilar_e_executar(
            ID + DATA + "01 A PIC 9.\n" + PROCEDURE + "    MOVE 1 TO B.\n    STOP RUN.")
        self.assertEqual(compilacao.returncode, 1)
        self.assertIsNone(execucao)
        self.assertFalse((pasta / "saida" / "prog").exists())

    def test_erro_em_tempo_de_execucao(self):
        compilacao, execucao, _ = compilar_e_executar(ID + """ENVIRONMENT DIVISION.
INPUT-OUTPUT SECTION.
FILE-CONTROL.
    SELECT ARQ ASSIGN TO "nao-existe.txt"
        ORGANIZATION IS LINE SEQUENTIAL.
DATA DIVISION.
FILE SECTION.
FD ARQ.
01 REG PIC X(10).
""" + PROCEDURE + """    OPEN INPUT ARQ.
    STOP RUN.""")
        self.assertEqual(compilacao.returncode, 0, compilacao.stderr)
        self.assertEqual(execucao.returncode, 1)
        self.assertIn("linha 13 do fonte", execucao.stderr)
        self.assertIn("status 35", execucao.stderr)



class CopyECallTest(unittest.TestCase):
    """Secao 6 (COPY) e CALL estatico entre programas."""

    def test_copy_inclui_copybook(self):
        compilacao, execucao, _ = compilar_e_executar(
            ID + DATA + "COPY REGISTRO.\n" + PROCEDURE +
            "    MOVE 'ANA' TO R-NOME\n    DISPLAY R-NOME '|' R-IDADE.\n    STOP RUN.",
            extras={"REGISTRO.cpy": "01 R.\n   05 R-NOME PIC X(5).\n"
                                    "   05 R-IDADE PIC 9(2) VALUE 30.\n"})
        self.assertEqual(compilacao.returncode, 0, compilacao.stderr)
        self.assertEqual(execucao.stdout, "ANA  |30\n")

    def test_copy_replacing_e_aninhado(self):
        compilacao, execucao, _ = compilar_e_executar(
            ID + DATA + "COPY CAMPOS REPLACING ==:P:== BY ==WS==\n    'X' BY 'Y'.\n" +
            PROCEDURE + "    DISPLAY WS-A WS-B.\n    STOP RUN.",
            extras={"CAMPOS.cpy": "01 :P:-A PIC X VALUE 'X'.\nCOPY OUTRO.\n",
                    "OUTRO.cpy": "01 :P:-B PIC 9 VALUE 7.\n"})
        self.assertEqual(compilacao.returncode, 0, compilacao.stderr)
        self.assertEqual(execucao.stdout, "Y7\n")

    def test_copy_nao_encontrado(self):
        compilacao, execucao, pasta = compilar_e_executar(
            ID + DATA + "COPY FALTANDO.\n" + PROCEDURE + "    STOP RUN.")
        self.assertEqual(compilacao.returncode, 1)
        self.assertIsNone(execucao)
        self.assertIn("prog.cob:5:8: erro de COPY: copybook 'FALTANDO' nao encontrado",
                      compilacao.stderr)
        self.assertFalse((pasta / "saida" / "prog").exists())

    def test_erro_dentro_do_copybook_aponta_o_copybook(self):
        compilacao, _, _ = compilar_e_executar(
            ID + DATA + "COPY RUIM.\n" + PROCEDURE + "    MOVE 1 TO X.\n    STOP RUN.",
            extras={"RUIM.cpy": "01 X PIC A(3).\n01 X PIC 9.\n"})
        self.assertEqual(compilacao.returncode, 1)
        self.assertIn("em RUIM.cpy, linha 2, coluna 8: identificador 'X' duplicado",
                      compilacao.stderr)

    def test_copy_recursivo(self):
        compilacao, _, _ = compilar_e_executar(
            ID + DATA + "COPY A.\n" + PROCEDURE + "    STOP RUN.",
            extras={"A.cpy": "COPY B.\n", "B.cpy": "COPY A.\n"})
        self.assertEqual(compilacao.returncode, 1)
        self.assertIn("B.cpy:1:8: erro de COPY: inclusao recursiva do copybook", compilacao.stderr)

    def test_call_com_linkage_e_return_code(self):
        sub = ("IDENTIFICATION DIVISION.\nPROGRAM-ID. DOBRO.\nDATA DIVISION.\n"
               "WORKING-STORAGE SECTION.\n01 CHAMADAS PIC 9 VALUE 0.\n"
               "LINKAGE SECTION.\n01 VALOR PIC 9(3).\n01 TEXTO PIC X(5).\n"
               "PROCEDURE DIVISION USING VALOR TEXTO.\n    ADD 1 TO CHAMADAS\n"
               "    COMPUTE VALOR = VALOR * 2\n    MOVE 'FEITO' TO TEXTO\n"
               "    MOVE CHAMADAS TO RETURN-CODE\n    GOBACK.\n")
        compilacao, execucao, pasta = compilar_e_executar(
            ID + DATA + "01 N PIC 9(3) VALUE 21.\n01 T PIC X(5).\n" + PROCEDURE +
            "    CALL 'DOBRO' USING N T\n    DISPLAY N ' ' T ' ' RETURN-CODE\n"
            "    CALL 'DOBRO' USING N T\n    DISPLAY N ' ' RETURN-CODE\n"
            "    CALL 'NENHUM' ON EXCEPTION DISPLAY 'SEM NENHUM' END-CALL\n"
            "    MOVE 0 TO RETURN-CODE\n    STOP RUN.",
            extras={"DOBRO.cbl": sub})
        self.assertEqual(compilacao.returncode, 0, compilacao.stderr)
        self.assertIn("programa 'NENHUM' chamado por CALL nao encontrado", compilacao.stderr)
        self.assertTrue((pasta / "saida" / "DOBRO.c").exists())
        self.assertEqual(execucao.stdout,
                         "042 FEITO +000000001\n084 +000000002\nSEM NENHUM\n")
        self.assertEqual(execucao.returncode, 0)

    def test_stop_run_devolve_return_code(self):
        compilacao, execucao, _ = compilar_e_executar(
            ID + PROCEDURE + "    MOVE 3 TO RETURN-CODE\n    STOP RUN.")
        self.assertEqual(compilacao.returncode, 0, compilacao.stderr)
        self.assertEqual(execucao.returncode, 3)

    def test_evaluate_when_parcial(self):
        compilacao, execucao, _ = compilar_e_executar(
            ID + DATA + "01 I PIC 99.\n01 X PIC XX.\n" + PROCEDURE + """    PERFORM VARYING I FROM 10 BY 5 UNTIL I > 20
       EVALUATE I
         WHEN LESS 15 DISPLAY I ' MENOR'
         WHEN > 15 DISPLAY I ' MAIOR'
         WHEN OTHER DISPLAY I ' IGUAL'
       END-EVALUATE
    END-PERFORM
    MOVE 'A1' TO X
    EVALUATE X
      WHEN IS NOT NUMERIC DISPLAY 'NAO NUMERICO'
    END-EVALUATE
    STOP RUN.""")
        self.assertEqual(compilacao.returncode, 0, compilacao.stderr)
        self.assertEqual(execucao.stdout, "10 MENOR\n15 IGUAL\n20 MAIOR\nNAO NUMERICO\n")


    def test_accept_sem_entrada_nao_trava(self):
        # Menu recursivo esperando resposta com a entrada padrao encerrada.
        compilacao, execucao, _ = compilar_e_executar(
            ID + DATA + "01 OP PIC 9.\n" + PROCEDURE +
            "MENU.\n    ACCEPT OP\n    IF OP NOT = 9 PERFORM MENU END-IF\n    STOP RUN.")
        self.assertEqual(compilacao.returncode, 0, compilacao.stderr)
        self.assertEqual(execucao.returncode, 1)
        self.assertIn("ACCEPT sem dados", execucao.stderr)

    def test_virgula_e_ponto_e_virgula_como_separadores(self):
        compilacao, execucao, _ = compilar_e_executar(
            ID + DATA + "01 N PIC 9(3) VALUE 1.\n01 M PIC 9(3) VALUE 2.\n" +
            PROCEDURE + "INICIO.\n    ADD 1, 2 TO N, M; DISPLAY N, M;\n"
            "    DISPLAY \"FIM\"; STOP RUN.")
        self.assertEqual(compilacao.returncode, 0, compilacao.stderr)
        self.assertEqual(execucao.stdout, "004005\nFIM\n")

    def test_recursao_sem_fim_nao_estoura_a_pilha(self):
        compilacao, execucao, _ = compilar_e_executar(
            ID + DATA + "01 N PIC 9(9) VALUE 0.\n" + PROCEDURE +
            "P1.\n    ADD 1 TO N\n    PERFORM P1.")
        self.assertEqual(compilacao.returncode, 0, compilacao.stderr)
        self.assertEqual(execucao.returncode, 1)
        self.assertIn("PERFORM aninhado demais", execucao.stderr)


if __name__ == "__main__":
    unittest.main()
