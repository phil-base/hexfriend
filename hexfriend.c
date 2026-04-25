#include	<stdio.h>
#include	<stdlib.h>
#include	<fcntl.h>
#include	<string.h>

/* defines */
#define	BLOCK		(4096*8)
#define	PER_LINE	20

#define	AS_HEX	0
#define	AS_CHAR	1

/* global variables */
char				*filename;
unsigned int	original_size;
int				display_mode;

void	log(char *s)
{
	printf("%s\n", s);
}

void	fatal(char *s)
{
	log(s);
	exit(1);
}

void	view(char *buffer, unsigned int size)
{
	int				line;
	int				i;
	unsigned int	offset = 0;

	for (line = 0; offset < size; line++)
	{
		printf("%5.5d ", line * PER_LINE);
		for (i = 0; i < PER_LINE && offset < size; ++i)
		{
			if (display_mode == AS_HEX)
				printf("%02.2x ", (unsigned char)buffer[offset]);
			else if (display_mode == AS_CHAR)
            {
				if (isprint(buffer[offset]))
                	printf("%c ", (unsigned char)buffer[offset]);
                else
                	printf("* ");
            }
			++offset;
		}
		printf("\n");
	}
}
void	command(char **buffer, unsigned int *used, unsigned int *size)
{
	int	selection;
	char	s[256];

	int	fd;

	int	window;
	int	offset;
	int	start;
	int	number;

	for (;;)
	{
		printf("\n");
		printf("\n");
		printf("File:\t%s\n", filename);
		printf("Start:\t%d\n", original_size);
		printf("Now:\t%d\n", *used);
		printf("\n");
		printf("Enter action:\n");
		printf("\n");
		printf("1. View entire file\n");
		printf("2. Set window size\n");
		printf("3. View segment\n");
		printf("4. Insert data\n");
		printf("5. Remove data\n");
		printf("6. Change data\n");
		printf("7. Create new file\n");
		printf("8. Toggle display mode\n");
		printf("9. Quit\n");

		printf("\n\nSelect:\t");
		gets(s);

		selection = atoi(s);

		switch(selection)
		{
		case 1:
			view(*buffer, *used);
			break;

		case 2:
			printf("\n\nWindow:\t");
			gets(s);
			if (atoi(s) > PER_LINE)
			{
				printf("\n\nWindow size cannot exceed %d.\n\n", PER_LINE);
				break;
			}
			window = atoi(s);
			printf("\nWindow set to %d\n\n", window);
			break;

		case 3:
			printf("\n\nOffset:\t");
			gets(s);
			if (atoi(s) > *used)
			{
				printf("\n\nFile size of %d exceeded\n\n", *used);
				break;
			}
			start = offset = atoi(s);
			printf("\n");
			printf("%5.5d ", offset);
			for (; offset < *used && ((offset - start) < window); ++offset)
				if (display_mode == AS_HEX)
					printf("%02.2x ", (unsigned char)(*buffer)[offset]);
				else if (display_mode == AS_CHAR)
                {
                    if (isprint((*buffer)[offset]))
						printf("%c ", (unsigned char)(*buffer)[offset]);
                    else
                    	printf("* ");
                }
			printf("\n");
			break;

		case 4:
			/* get and check offset to start */
			printf("\n\nOffset:\t");
			gets(s);
			if (atoi(s) > *used)
			{
				printf("\n\nFile size of %d exceeded\n\n", *used);
				break;
			}
			offset = atoi(s);

			/* do the deed */
			for (;;)
			{
				/* get the new value */
				printf("Data:\t");
				gets(s);
				if (*s == 'q' || *s == 'Q')
					break;

				/* need a bigger buffer? */
				if (*used >= *size)
				{
					*size += BLOCK;
					*buffer = realloc(*buffer, *size);
					if (*buffer == NULL)
						fatal("Out of memory");
				}

				/* shuffle insert and adapt - the usual */
				memmove(&((*buffer)[offset + 1]), &((*buffer)[offset]), *used - offset);
				(*buffer)[offset] = (unsigned char)atoi(s);
				(*used)++;
				offset++;
			}
			break;

		case 5:
			/* get and check offset to start */
			printf("\n\nOffset:\t");
			gets(s);
			if (atoi(s) > *used)
			{
				printf("\n\nFile size of %d exceeded\n\n", *used);
				break;
			}
			offset = atoi(s);

			/* how many? */
			printf("Bytes:\t");
			gets(s);
			number = atoi(s);

			/* adjust */
			if ((offset + number) > *used)
				number = *used - offset;

			/* do the deed */
			memmove(&((*buffer)[offset]), &((*buffer)[offset + number]), *used - (offset + number));
			*used -= number;

			break;

		case 6:
			/* get and check offset to start */
			printf("\n\nOffset:\t");
			gets(s);
			if (atoi(s) > *used)
			{
				printf("\n\nFile size of %d exceeded\n\n", *used);
				break;
			}
			offset = atoi(s);

			/* do the deed */
			for (;;)
			{
				/* get the new value */
				printf("Data:\t");
				gets(s);
				if (*s == 'q' || *s == 'Q')
					break;

				/* just overwrite - the delicate way */
				(*buffer)[offset] = (unsigned char)atoi(s);
				offset++;

				/* no more */
				if (offset >= *used)
					break;
			}
			break;

		case 7:
			printf("\n\nFile:\t");
			gets(s);

			    fd = open(s, O_WRONLY | O_CREAT | O_TRUNC);
			if (fd < 0)
			{
				log("Failed on open()");
				break;
			}

			number = write(fd, *buffer, *used);
			if (number != *used)
				log("Failed on write()");

			(void)close(fd);

			break;

		case 8:
			switch (display_mode)
			{
			case AS_HEX:
				display_mode = AS_CHAR;
				break;

			case AS_CHAR:
			default:
				display_mode = AS_HEX;
				break;
			}

			printf("Display mode: %s.\n",
				display_mode == AS_CHAR ? "character" : "hex");

			break;

		case 9:
			return;

		case 0:
		default:
			printf("Invalid selection\n");
			break;
		}

	}
}

main()
{
	char	s[256];
	int	fd;

	char				*buffer;
	unsigned int	size;
	unsigned int	used;

	printf("Enter file name: ");
	gets(s);

	fd = open(s, O_RDONLY);
	if (fd == -1)
		fatal("Could not open file");

	display_mode = AS_HEX;
	used = 0;
	size = BLOCK;
	buffer = malloc(size);
	if (buffer == NULL)
		fatal("Out of memory");

	used = read(fd, buffer, size);
	if (used == size)
		log("Read file OK - large - processing first chunk only.");
	else if (used > 0)
		log("Read file OK.");
	else if (used == 0)
		log("File empty.");
	else if (used == -1)
		fatal("Failed on read().");

	filename = strdup(s);
	original_size = used;

	(void)command(&buffer, &used, &size);

	return;
}
